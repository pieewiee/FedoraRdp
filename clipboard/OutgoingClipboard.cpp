// SPDX-License-Identifier: GPL-2.0-or-later
#include "OutgoingClipboard.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QtEndian>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

#include <freerdp/utils/cliprdr_utils.h>

using namespace Qt::StringLiterals;

namespace KRdp
{
namespace
{
constexpr int maxEntries = 16384;
constexpr UINT32 maxChunk = 4 * 1024 * 1024;

struct Handle {
    explicit Handle(int descriptor)
        : fd(descriptor)
    {
    }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    ~Handle()
    {
        if (fd >= 0) {
            ::close(fd);
        }
    }
    int fd;
};

// Resolve the selected parent once (e.g. /home -> /var/home). Never follow
// symlinks within the selection, including on subsequent range requests.
int openPath(const QByteArray &path)
{
    open_how how{};
    how.flags = O_PATH | O_CLOEXEC;
    how.resolve = RESOLVE_NO_SYMLINKS;
    return int(syscall(SYS_openat2, AT_FDCWD, path.constData(), &how, sizeof(how)));
}

struct File {
    QByteArray path;
    struct stat identity;

    bool read(const CLIPRDR_FILE_CONTENTS_REQUEST &request, QByteArray &result) const
    {
        if (!S_ISREG(identity.st_mode)) {
            return false;
        }
        const quint64 size = identity.st_size;
        if (request.dwFlags == FILECONTENTS_SIZE && request.cbRequested == sizeof(size)) {
            result.resize(sizeof(size));
            qToLittleEndian(size, result.data());
            return true;
        }

        const quint64 offset = (quint64(request.nPositionHigh) << 32) | request.nPositionLow;
        if (request.dwFlags != FILECONTENTS_RANGE || offset > size) {
            return false;
        }

        Handle ref{openPath(path)};
        struct stat st{};
        if (ref.fd < 0 || fstat(ref.fd, &st) || !S_ISREG(st.st_mode) || st.st_dev != identity.st_dev
            || st.st_ino != identity.st_ino || st.st_size != identity.st_size || st.st_mtim.tv_sec != identity.st_mtim.tv_sec
            || st.st_mtim.tv_nsec != identity.st_mtim.tv_nsec) {
            return false;
        }
        // Open the checked inode, even if a path component is now replaced.
        const QByteArray pinned = "/proc/self/fd/" + QByteArray::number(ref.fd);
        Handle input{::open(pinned.constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)};
        if (input.fd < 0) {
            return false;
        }
        const auto count = std::min<quint64>({request.cbRequested, maxChunk, size - offset});
        result.resize(count);
        qsizetype done = 0;
        while (done < result.size()) {
            const auto n = ::pread(input.fd, result.data() + done, result.size() - done, offset + done);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                return false;
            }
            done += n;
        }
        return true;
    }
};

struct CloseDir {
    void operator()(DIR *dir) const { closedir(dir); }
};
}

// An offer is published under the mutex. After that only the serial cliprdr
// callbacks touch its lock, descriptor array and index of local files.
struct OutgoingClipboard::Offer {
    QList<QUrl> urls;
    UINT32 lockId = 0;
    QList<File> files;
    QByteArray wire;

    bool append(const QByteArray &path, const QString &relative, dev_t parentDevice, std::vector<FILEDESCRIPTORW> &descriptors)
    {
        Handle handle{openPath(path)};
        struct stat st{};
        if (handle.fd < 0) {
            return parentDevice && errno == ELOOP; // skip nested links
        }
        if (fstat(handle.fd, &st)) {
            return false;
        }
        if ((parentDevice && st.st_dev != parentDevice) || (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))) {
            return parentDevice != 0;
        }
        if (!parentDevice) {
            struct statfs fs{};
            // Reading our own clipboard mount here would deadlock this channel.
            if (fstatfs(handle.fd, &fs) || fs.f_type == FUSE_SUPER_MAGIC || fs.f_type == PROC_SUPER_MAGIC || fs.f_type == SYSFS_MAGIC) {
                return false;
            }
        }
        if (relative.size() >= 260 || files.size() >= maxEntries || relative.contains(u':')
            || relative.contains(u'\r') || relative.contains(u'\n')) {
            return false;
        }

        auto &descriptor = descriptors.emplace_back();
        descriptor.dwFlags = FD_ATTRIBUTES | FD_FILESIZE | FD_WRITESTIME;
        descriptor.dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        const quint64 size = S_ISDIR(st.st_mode) ? 0 : st.st_size;
        descriptor.nFileSizeHigh = UINT32(size >> 32);
        descriptor.nFileSizeLow = UINT32(size);
        constexpr qint64 unixEpochInWindowsSeconds = 11644473600LL;
        const quint64 ticks = (std::max<qint64>(st.st_mtime, -unixEpochInWindowsSeconds) + unixEpochInWindowsSeconds) * 10000000ULL;
        descriptor.ftLastWriteTime.dwHighDateTime = UINT32(ticks >> 32);
        descriptor.ftLastWriteTime.dwLowDateTime = UINT32(ticks);
        std::memcpy(descriptor.cFileName, relative.utf16(), relative.size() * sizeof(char16_t));
        files.append({path, st});
        if (!S_ISDIR(st.st_mode)) {
            return true;
        }

        Handle dirFd{openat(handle.fd, ".", O_DIRECTORY | O_RDONLY | O_CLOEXEC)};
        if (dirFd.fd < 0) {
            return false;
        }
        std::unique_ptr<DIR, CloseDir> dir(fdopendir(dirFd.fd));
        if (!dir) {
            return false;
        }
        dirFd.fd = -1; // owned by DIR
        for (;;) {
            errno = 0;
            const auto *item = readdir(dir.get());
            if (!item) {
                return errno == 0;
            }
            const QByteArray name(item->d_name);
            if (name == "." || name == "..") {
                continue;
            }
            if (name.contains('\\') || !name.isValidUtf8()
                || !append(path + '/' + name, relative + u'\\' + QString::fromUtf8(name), st.st_dev, descriptors)) {
                return false;
            }
        }
    }

    bool prepare(bool huge)
    {
        if (!wire.isEmpty()) {
            return true;
        }
        files.clear();
        std::vector<FILEDESCRIPTORW> descriptors;
        QSet<QString> roots;
        for (const auto &url : urls) {
            const QFileInfo source(url.toLocalFile());
            const QString name = source.fileName();
            const QString parent = source.dir().canonicalPath();
            if (parent.isEmpty() || name.isEmpty() || name == u"." || name == u".." || name.contains(u'\\') || roots.contains(name)
                || !append(QFile::encodeName(QDir(parent).filePath(name)), name, 0, descriptors)) {
                files.clear();
                return false;
            }
            roots.insert(name);
        }
        BYTE *data = nullptr;
        UINT32 size = 0;
        const UINT32 flags = CB_STREAM_FILECLIP_ENABLED | (huge ? CB_HUGE_FILE_SUPPORT_ENABLED : 0);
        const auto rc = cliprdr_serialize_file_list_ex(flags, descriptors.data(), descriptors.size(), &data, &size);
        if (rc == CHANNEL_RC_OK && data && size > 4) {
            wire = QByteArray(reinterpret_cast<const char *>(data), size);
        }
        free(data);
        return !wire.isEmpty();
    }
};

std::shared_ptr<OutgoingClipboard::Offer> OutgoingClipboard::current()
{
    std::lock_guard guard(m_mutex);
    return m_offer;
}

bool OutgoingClipboard::select(const QList<QUrl> &urls)
{
    std::lock_guard guard(m_mutex);
    m_offer.reset();
    if (urls.isEmpty() || urls.size() > maxEntries) {
        return false;
    }
    QList<QUrl> normalized;
    for (const auto &entry : urls) {
        const auto url = entry.adjusted(QUrl::StripTrailingSlash);
        const auto path = url.toLocalFile();
        if (!url.isValid() || !url.isLocalFile() || !url.authority().isEmpty() || url.hasQuery() || url.hasFragment()
            || !path.startsWith(u'/') || path == u"/" || path.contains(QChar::Null)
            || QDir::cleanPath(path) != path || path.startsWith(u"/tmp/FreeRDP.")) {
            return false;
        }
        normalized.append(url);
    }
    m_offer = std::make_shared<Offer>();
    m_offer->urls.swap(normalized);
    return true;
}

void OutgoingClipboard::lock(UINT32 id)
{
    if (auto offer = current()) {
        offer->lockId = id;
    }
}

void OutgoingClipboard::unlock(UINT32 id)
{
    if (auto offer = current(); offer && offer->lockId == id) {
        offer->lockId = 0;
    }
}

UINT OutgoingClipboard::sendList(CliprdrServerContext *channel)
{
    auto offer = current();
    CLIPRDR_FORMAT_DATA_RESPONSE reply{};
    reply.common.msgType = CB_FORMAT_DATA_RESPONSE;
    reply.common.msgFlags = CB_RESPONSE_FAIL;
    if (offer && offer->lockId && offer->prepare(channel->hasHugeFileSupport) && offer == current()) {
        reply.common.msgFlags = CB_RESPONSE_OK;
        reply.common.dataLen = offer->wire.size();
        reply.requestedFormatData = reinterpret_cast<const BYTE *>(offer->wire.constData());
    }
    return channel->ServerFormatDataResponse(channel, &reply);
}

UINT OutgoingClipboard::sendContents(CliprdrServerContext *channel, const CLIPRDR_FILE_CONTENTS_REQUEST &request)
{
    auto offer = current();
    QByteArray bytes;
    CLIPRDR_FILE_CONTENTS_RESPONSE reply{};
    reply.common.msgType = CB_FILECONTENTS_RESPONSE;
    reply.common.msgFlags = CB_RESPONSE_FAIL;
    reply.streamId = request.streamId;
    if (offer && !offer->wire.isEmpty() && request.haveClipDataId && offer->lockId && request.clipDataId == offer->lockId
        && request.listIndex < UINT32(offer->files.size()) && offer->files.at(request.listIndex).read(request, bytes) && offer == current()) {
        reply.common.msgFlags = CB_RESPONSE_OK;
        reply.cbRequested = bytes.size();
        reply.requestedData = reinterpret_cast<const BYTE *>(bytes.constData());
    }
    return channel->ServerFileContentsResponse(channel, &reply);
}

}
