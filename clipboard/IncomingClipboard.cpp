// SPDX-License-Identifier: GPL-2.0-or-later
#include "IncomingClipboard.h"

#include <QDir>
#include <QHash>
#include <QUrl>
#include <QtEndian>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <unistd.h>

#include <freerdp/utils/cliprdr_utils.h>

using namespace Qt::StringLiterals;

namespace KRdp
{

// MS-RDPECLIP 2.2.5.2.3. FreeRDP indexes the original list when reading.
// Reject the entire offer if a name cannot be mapped safely and unambiguously.
QStringList incomingFileNames(const BYTE *data, UINT32 size)
{
    constexpr UINT32 descriptorSize = 592;
    constexpr UINT32 maxEntries = 16384;
    if (!data || size < 4) {
        return {};
    }
    const auto count = qFromLittleEndian<quint32>(data);
    if (!count || count > maxEntries || size != 4 + count * descriptorSize) {
        return {};
    }

    FILEDESCRIPTORW *raw = nullptr;
    UINT32 parsed = 0;
    const UINT status = cliprdr_parse_file_list(data, size, &raw, &parsed);
    std::unique_ptr<FILEDESCRIPTORW, decltype(&std::free)> descriptors(raw, &std::free);
    if (status != CHANNEL_RC_OK || !raw || parsed != count) {
        return {};
    }

    QHash<QString, bool> seen;
    QStringList names;
    for (UINT32 i = 0; i < count; ++i) {
        const auto &entry = raw[i];
        const auto &name = entry.cFileName;
        const auto end = std::find(std::begin(name), std::end(name), 0);
        if (end == std::end(name) || end == name || (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            || ((entry.dwFlags & FD_FILESIZE) && entry.nFileSizeHigh > INT32_MAX)) {
            return {};
        }
        const QStringView view(reinterpret_cast<const char16_t *>(name), end - name);
        if (!view.isValidUtf16()) {
            return {};
        }
        const QString path = view.toString().replace(u'\\', u'/');
        const auto slash = path.lastIndexOf(u'/');
        const auto leaf = path.sliced(slash + 1);
        // Parents must already be directories. This also rejects absolute
        // paths and empty, dot or traversal components at every depth.
        if (leaf.isEmpty() || leaf == u"." || leaf == u".." || leaf.contains(u':') || leaf.contains(u'\r') || leaf.contains(u'\n')
            || leaf.toUtf8().size() > 255 || seen.contains(path) || (slash >= 0 && !seen.value(path.first(slash)))) {
            return {};
        }
        seen.insert(path, entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        if (slash < 0) {
            names.append(path);
        }
    }
    return names;
}

// The wire messages for receiving files are symmetric. Connect only read,
// lock and unlock to FreeRDP's client-side, read-only virtual filesystem.
template<auto Send, typename Packet>
UINT IncomingClipboard::forward(CliprdrClientContext *client, const Packet *packet)
{
    auto *files = static_cast<CliprdrFileContext *>(client->custom);
    auto *self = static_cast<IncomingClipboard *>(cliprdr_file_context_get_context(files));
    std::lock_guard lock(self->m_writeLock);
    auto *channel = self->m_channel;
    return channel ? (channel->*Send)(channel, packet) : ERROR_OPERATION_ABORTED;
}

IncomingClipboard::IncomingClipboard(CliprdrServerContext *channel, bool enableFiles)
    : m_channel(channel)
{
    if (enableFiles && access("/dev/fuse", R_OK | W_OK) == 0) {
        m_clipboard = ClipboardCreate();
        m_files = cliprdr_file_context_new(this);
    }
    m_adapter.ClientFileContentsRequest = forward<&CliprdrServerContext::ServerFileContentsRequest>;
    m_adapter.ClientLockClipboardData = forward<&CliprdrServerContext::ServerLockClipboardData>;
    m_adapter.ClientUnlockClipboardData = forward<&CliprdrServerContext::ServerUnlockClipboardData>;
    const bool ready = m_clipboard && m_files && cliprdr_file_context_has_local_support(m_files)
        && cliprdr_file_context_init(m_files, &m_adapter) && m_adapter.ServerFileContentsResponse;
    channel->streamFileClipEnabled = ready;
    channel->fileClipNoFilePaths = ready;
    channel->canLockClipData = ready;
    channel->hasHugeFileSupport = ready;
}

void IncomingClipboard::detach()
{
    // Called before Stop closes the virtual channel. No writes may race Close.
    std::lock_guard lock(m_writeLock);
    m_channel = nullptr;
}

IncomingClipboard::~IncomingClipboard()
{
    detach();
    if (m_adapter.custom) {
        cliprdr_file_context_uninit(m_files, &m_adapter);
    }
    cliprdr_file_context_free(m_files);
    if (m_clipboard) {
        ClipboardDestroy(m_clipboard);
    }
}

bool IncomingClipboard::negotiated()
{
    std::lock_guard lock(m_writeLock);
    // FreeRDP intersects our capabilities with the peer's before this callback.
    // Require a fresh clipDataId per offer so old URLs cannot name new files.
    m_negotiated = m_channel && m_adapter.ServerFileContentsResponse && m_channel->streamFileClipEnabled && m_channel->canLockClipData
        && cliprdr_file_context_has_local_support(m_files)
        && cliprdr_file_context_remote_set_flags(m_files, CB_STREAM_FILECLIP_ENABLED | CB_CAN_LOCK_CLIPDATA);
    return m_negotiated;
}

void IncomingClipboard::releaseFiles()
{
    if (m_selection) {
        if (cliprdr_file_context_notify_new_client_format_list(m_files) != CHANNEL_RC_OK) {
            m_negotiated = false;
        }
        m_selection = false;
    }
}

void IncomingClipboard::cancel()
{
    releaseFiles();
    m_next = {};
    m_stale = m_pending.id != 0;
}

void IncomingClipboard::select(const CLIPRDR_FORMAT_LIST &list)
{
    cancel();
    Format choice;
    for (UINT32 i = 0; i < list.numFormats; ++i) {
        const auto &format = list.formats[i];
        if (m_negotiated && format.formatId && format.formatName && std::strcmp(format.formatName, "FileGroupDescriptorW") == 0) {
            choice = {format.formatId, true};
            break;
        }
        if (format.formatId == CF_TEXT || format.formatId == CF_OEMTEXT || format.formatId == CF_UNICODETEXT) {
            choice = {CF_UNICODETEXT, false};
        }
    }
    // FORMAT_DATA_RESPONSE carries no format ID. Drain one outstanding
    // request before asking for the newest selection (including local copies).
    if (m_pending.id) {
        m_next = choice;
    } else {
        request(choice);
    }
}

void IncomingClipboard::request(Format format)
{
    if (!format.id) {
        return;
    }
    if (format.files) {
        if (cliprdr_file_context_notify_new_server_format_list(m_files) != CHANNEL_RC_OK) {
            return;
        }
        m_selection = true;
    }
    CLIPRDR_FORMAT_DATA_REQUEST packet{};
    packet.common.msgType = CB_FORMAT_DATA_REQUEST;
    packet.common.dataLen = 4;
    packet.requestedFormatId = format.id;
    {
        std::lock_guard lock(m_writeLock);
        if (m_channel && m_channel->ServerFormatDataRequest(m_channel, &packet) == CHANNEL_RC_OK) {
            m_pending = format;
            return;
        }
    }
    releaseFiles();
}

std::unique_ptr<QMimeData> IncomingClipboard::fileUrls(const CLIPRDR_FORMAT_DATA_RESPONSE &reply)
{
    const auto names = incomingFileNames(reply.requestedFormatData, reply.common.dataLen);
    if (names.isEmpty() || !cliprdr_file_context_update_server_data(m_files, m_clipboard, reply.requestedFormatData, reply.common.dataLen)) {
        return {};
    }
    const auto *base = ClipboardGetDelegate(m_clipboard)->basePath;
    if (!base || !QDir::isAbsolutePath(QString::fromUtf8(base))) {
        return {};
    }
    const QDir directory(QString::fromUtf8(base));
    QList<QUrl> urls;
    for (const auto &name : names) {
        urls.append(QUrl::fromLocalFile(directory.filePath(name)));
    }
    auto data = std::make_unique<QMimeData>();
    data->setUrls(urls);
    data->setData(u"application/x-kde-cutselection"_s, "0");
    return data;
}

bool IncomingClipboard::receive(const CLIPRDR_FORMAT_DATA_RESPONSE &reply, std::unique_ptr<QMimeData> &data)
{
    const auto pending = std::exchange(m_pending, {});
    if (std::exchange(m_stale, false)) {
        request(std::exchange(m_next, {}));
        return false;
    }
    if (!pending.id) {
        return false;
    }
    const bool ok = (reply.common.msgFlags & CB_RESPONSE_OK) && reply.requestedFormatData;
    if (pending.files) {
        data = ok ? fileUrls(reply) : nullptr;
        if (!data) {
            releaseFiles();
        }
        return true;
    }
    if (!ok) {
        return false;
    }
    const auto size = reply.common.dataLen;
    if (size < 2 || size % 2) {
        data.reset();
        return true;
    }
    // CF_UNICODETEXT normally has a terminating NUL. Keep the final
    // character of text from clients which omit it.
    auto length = size / 2;
    if (qFromLittleEndian<quint16>(reply.requestedFormatData + size - 2) == 0) {
        --length;
    }
    QString text(length, Qt::Uninitialized);
    qFromLittleEndian<char16_t>(reply.requestedFormatData, length, text.data());
    data = std::make_unique<QMimeData>();
    data->setText(text);
    return true;
}

UINT IncomingClipboard::receiveContents(const CLIPRDR_FILE_CONTENTS_RESPONSE *reply)
{
    return m_adapter.ServerFileContentsResponse ? m_adapter.ServerFileContentsResponse(&m_adapter, reply) : CHANNEL_RC_OK;
}

}
