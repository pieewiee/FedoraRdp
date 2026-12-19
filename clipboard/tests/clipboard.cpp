// SPDX-License-Identifier: GPL-2.0-or-later
#include "IncomingClipboard.h"
#include "OutgoingClipboard.h"
#include <QDir>
#include <QTemporaryDir>
#include <QtEndian>
#include <QFile>
#include <QSemaphore>
#include <QUrl>
#include <chrono>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <future>
#include <thread>
#include <vector>
#include <freerdp/utils/cliprdr_utils.h>

using namespace KRdp;
using namespace Qt::StringLiterals;

namespace
{
QByteArray descriptors(const QStringList &names)
{
    std::vector<FILEDESCRIPTORW> files(names.size());
    for (qsizetype i = 0; i < names.size(); ++i) {
        auto &file = files[i];
        file.dwFlags = FD_FILESIZE | FD_ATTRIBUTES;
        const QString &name = names[i];
        assert(size_t(name.size()) < std::size(file.cFileName));
        memcpy(file.cFileName, name.utf16(), name.size() * sizeof(char16_t));
        file.dwFileAttributes = name == u"folder" ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        file.nFileSizeLow = name.endsWith(u".bin") ? 4 : 0;
    }
    BYTE *data = nullptr;
    UINT32 size = 0;
    assert(cliprdr_serialize_file_list_ex(CB_STREAM_FILECLIP_ENABLED, files.data(), files.size(), &data, &size) == CHANNEL_RC_OK);
    QByteArray wire(reinterpret_cast<const char *>(data), size);
    free(data);
    return wire;
}

QStringList names(const QByteArray &list)
{
    return incomingFileNames(reinterpret_cast<const BYTE *>(list.constData()), list.size());
}

const QStringList paths = {u"folder"_s, u"folder\\nested.bin"_s, u"🖇 ä #%20.bin"_s, u"empty"_s};
CLIPRDR_FORMAT offer[] = {{CF_TEXT, nullptr}, {CF_UNICODETEXT, nullptr}, {0xd015, const_cast<char *>("FileGroupDescriptorW")}};
const CLIPRDR_FORMAT_LIST mixed = {{}, 3, offer};
const CLIPRDR_FORMAT_LIST textOnly = {{}, 2, offer};

struct Peer {
    CliprdrServerContext channel{};
    QList<UINT32> requests;
    UINT32 locked = 0;
    QSemaphore reads;
    CLIPRDR_FILE_CONTENTS_REQUEST read{};

    Peer()
    {
        channel.custom = this;
        channel.ServerFormatDataRequest = [](auto *ctx, const CLIPRDR_FORMAT_DATA_REQUEST *req) -> UINT {
            static_cast<Peer *>(ctx->custom)->requests.append(req->requestedFormatId);
            return CHANNEL_RC_OK;
        };
        channel.ServerLockClipboardData = [](auto *ctx, const CLIPRDR_LOCK_CLIPBOARD_DATA *req) -> UINT {
            auto *peer = static_cast<Peer *>(ctx->custom);
            assert(!peer->locked && req->clipDataId);
            peer->locked = req->clipDataId;
            return CHANNEL_RC_OK;
        };
        channel.ServerUnlockClipboardData = [](auto *ctx, const CLIPRDR_UNLOCK_CLIPBOARD_DATA *req) -> UINT {
            auto *peer = static_cast<Peer *>(ctx->custom);
            assert(peer->locked == req->clipDataId);
            peer->locked = 0;
            return CHANNEL_RC_OK;
        };
        channel.ServerFileContentsRequest = [](auto *ctx, const CLIPRDR_FILE_CONTENTS_REQUEST *req) -> UINT {
            auto *peer = static_cast<Peer *>(ctx->custom);
            peer->read = *req;
            peer->reads.release();
            return CHANNEL_RC_OK;
        };
    }
};

CLIPRDR_FORMAT_DATA_RESPONSE response(const QByteArray &bytes)
{
    CLIPRDR_FORMAT_DATA_RESPONSE reply{};
    reply.common.msgFlags = CB_RESPONSE_OK;
    reply.common.dataLen = bytes.size();
    reply.requestedFormatData = reinterpret_cast<const BYTE *>(bytes.constData());
    return reply;
}

void testOutgoing()
{
    QTemporaryDir root;
    assert(root.isValid());
    const auto source = root.filePath(u"Ä # 100%.bin"_s);
    const auto url = QUrl::fromLocalFile(source);
    const auto folder = root.filePath(u"Ordner"_s);
    assert(QDir().mkdir(folder));
    const auto nested = folder + u"/Inhalt"_s;
    const auto link = folder + u"/link"_s;
    const QByteArray payload("A\xff\0Z", 4);
    for (const auto &path : {source, nested}) {
        QFile out(path);
        assert(out.open(QIODevice::WriteOnly) && out.write(payload) == payload.size());
    }
    assert(QFile::link(source, link));

    struct Response {
        bool ok = false;
        QByteArray data;
    } response;
    CliprdrServerContext channel{};
    channel.custom = &response;
    channel.hasHugeFileSupport = true;
    channel.ServerFormatDataResponse = [](auto *ctx, const CLIPRDR_FORMAT_DATA_RESPONSE *reply) -> UINT {
        auto *r = static_cast<Response *>(ctx->custom);
        r->ok = reply->common.msgFlags == CB_RESPONSE_OK;
        r->data = QByteArray(reinterpret_cast<const char *>(reply->requestedFormatData), reply->common.dataLen);
        return CHANNEL_RC_OK;
    };
    channel.ServerFileContentsResponse = [](auto *ctx, const CLIPRDR_FILE_CONTENTS_RESPONSE *reply) -> UINT {
        assert(reply->streamId == 42);
        auto *r = static_cast<Response *>(ctx->custom);
        r->ok = reply->common.msgFlags == CB_RESPONSE_OK;
        r->data = QByteArray(reinterpret_cast<const char *>(reply->requestedData), reply->cbRequested);
        return CHANNEL_RC_OK;
    };

    OutgoingClipboard send;
    assert(!send.select({QUrl(u"https://example.org/a"_s)}));
    assert(!send.select({QUrl(u"file://other/files"_s)}));
    assert(!send.select({QUrl::fromLocalFile(u"/"_s)}));
    assert(!send.select({QUrl::fromLocalFile(u"/tmp/FreeRDP.example/1/file"_s)}));
    assert(send.select({QUrl::fromLocalFile(link)}));
    send.lock(1);
    assert(send.sendList(&channel) == CHANNEL_RC_OK && !response.ok);
    assert(send.select({url, QUrl::fromLocalFile(folder + u'/')}));
    assert(send.sendList(&channel) == CHANNEL_RC_OK && !response.ok);
    send.lock(2);
    assert(send.sendList(&channel) == CHANNEL_RC_OK && response.ok);
    assert(names(response.data) == QStringList({url.fileName(), u"Ordner"_s}));
    assert(qFromLittleEndian<quint32>(response.data.constData()) == 3); // skip the nested link
    assert(!response.data.contains(root.path().toUtf8()));

    CLIPRDR_FILE_CONTENTS_REQUEST request{};
    request.streamId = 42;
    request.haveClipDataId = true;
    request.clipDataId = 2;
    request.dwFlags = FILECONTENTS_SIZE;
    request.cbRequested = 8;
    const auto read = [&] {
        assert(send.sendContents(&channel, request) == CHANNEL_RC_OK);
        return response.ok;
    };
    assert(read() && response.data.size() == 8 && qFromLittleEndian<quint64>(response.data.constData()) == 4);
    request.dwFlags = FILECONTENTS_RANGE;
    request.nPositionLow = 1;
    request.cbRequested = 2;
    assert(read() && response.data == payload.mid(1, 2));
    request.nPositionLow = 0;
    request.listIndex = 2;
    request.cbRequested = UINT32_MAX;
    assert(read() && response.data == payload);
    request.listIndex = 1;
    assert(!read()); // directory
    request.listIndex = 3;
    assert(!read()); // outside the offer
    request.listIndex = 0;
    request.clipDataId = 1;
    assert(!read());
    request.clipDataId = 2;
    request.haveClipDataId = false;
    assert(!read());
    request.haveClipDataId = true;
    request.nPositionHigh = 1;
    assert(!read());
    request.nPositionHigh = 0;
    assert(QFile::remove(source) && QFile::link(nested, source));
    assert(!read()); // replaced after the offer
    request.listIndex = 2;
    assert(read());
    send.unlock(2);
    assert(!read());
    send.lock(3);
    request.clipDataId = 3;
    assert(!send.select({}) && !read());
}

void testFiles()
{
    Peer peer;
    IncomingClipboard clipboard(&peer.channel, true);
    assert(peer.channel.streamFileClipEnabled && !peer.channel.ClientFileContentsRequest);
    peer.channel.canLockClipData = false;
    assert(!clipboard.negotiated());
    peer.channel.canLockClipData = true;
    assert(clipboard.negotiated());
    std::unique_ptr<QMimeData> data;
    clipboard.select(mixed);
    assert(peer.locked && peer.requests == QList<UINT32>{0xd015});
    assert(clipboard.receive(response(descriptors(paths)), data) && data);
    const auto urls = data->urls();
    assert(urls.size() == 3 && urls[1].fileName() == paths[2] && urls[2].fileName() == paths[3]);
    assert(data->data(u"application/x-kde-cutselection"_s) == "0");
    assert(peer.reads.available() == 0);

    const QString file = urls.first().toLocalFile() + u"/nested.bin"_s;
    for (int i = 0; i < 100 && !QFile::exists(file); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    auto read = std::async(std::launch::async, [file] {
        QFile input(file);
        assert(input.open(QIODevice::ReadOnly | QIODevice::Unbuffered));
        return input.read(4);
    });
    assert(peer.reads.tryAcquire(1, 3000));
    assert(peer.read.haveClipDataId && peer.read.clipDataId == peer.locked && peer.read.listIndex == 1);
    assert(peer.read.dwFlags == FILECONTENTS_RANGE && peer.read.cbRequested >= 4);
    const BYTE bytes[] = {0, 0xff, 0x0d, 0x0a};
    CLIPRDR_FILE_CONTENTS_RESPONSE content{};
    content.streamId = peer.read.streamId;
    content.common.msgFlags = CB_RESPONSE_OK;
    content.common.dataLen = 4 + sizeof(bytes);
    content.cbRequested = sizeof(bytes);
    content.requestedData = bytes;
    assert(clipboard.receiveContents(&content) == CHANNEL_RC_OK);
    assert(read.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    assert(read.get() == QByteArray(reinterpret_cast<const char *>(bytes), sizeof(bytes)));

    clipboard.select(textOnly);
    assert(!peer.locked && !QFile::exists(file));
    clipboard.select(mixed);
    assert(!clipboard.receive(response(QByteArray("X\0\0\0", 4)), data));
    assert(peer.locked && peer.requests.last() == 0xd015);
    assert(clipboard.receive(response(descriptors({u"..\\unsafe"_s})), data));
    assert(!data && !peer.locked);
    clipboard.select(mixed);
    assert(clipboard.receive(response(descriptors(paths)), data));
    assert(data && data->urls().first() != urls.first());
    clipboard.detach();
}
}

int main(int argc, char **argv)
{
    assert(names(descriptors(paths)) == QStringList({paths[0], paths[2], paths[3]}));
    for (const auto &name : {u"../x", u"..\\x", u"folder\\..", u"/abs", u"C:\\abs", u"folder//x", u"missing/child", u"file/child", u"file", u"folder", u".", u"a\nb"}) {
        assert(names(descriptors({u"folder"_s, u"file"_s, QString(name)})).isEmpty());
    }
    assert(names(descriptors(paths).chopped(1)).isEmpty());
    assert(names(QByteArray(4, '\xff')).isEmpty());
    assert(names(QByteArray()).isEmpty());

    Peer peer;
    IncomingClipboard clipboard(&peer.channel, false);
    assert(!peer.channel.streamFileClipEnabled);
    assert(!clipboard.negotiated());
    std::unique_ptr<QMimeData> data;
    const QByteArray text("A\0\0\0", 4);
    clipboard.select(mixed);
    clipboard.select(textOnly);
    clipboard.select(mixed);
    assert(peer.requests == QList<UINT32>{CF_UNICODETEXT});
    assert(!clipboard.receive(response(text), data));
    assert(peer.requests.size() == 2);
    assert(clipboard.receive(response(text), data) && data->text() == u"A");
    clipboard.select(textOnly);
    assert(clipboard.receive(response(QByteArray("X\0", 2)), data) && data->text() == u"X");
    clipboard.select(textOnly);
    clipboard.cancel();
    assert(!clipboard.receive(response(text), data));
    assert(!clipboard.receive(response(text), data));
    puts("Clipboard format, path and selection tests passed");
    testOutgoing();
    puts("Clipboard send, locking and replacement tests passed");
    if (argc > 1 && std::strcmp(argv[1], "--fuse") == 0) {
        testFiles();
        puts("Clipboard FUSE read and cleanup tests passed");
    }
}
