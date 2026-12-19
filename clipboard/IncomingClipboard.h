// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QMimeData>
#include <QStringList>
#include <memory>
#include <mutex>

#include <freerdp/client/client_cliprdr_file.h>
#include <freerdp/server/cliprdr.h>

namespace KRdp
{

QStringList incomingFileNames(const BYTE *data, UINT32 size);

// The Qt thread owns the selection. FreeRDP handles file reads on its FUSE
// thread and file replies on the channel thread, independently of Qt.
class IncomingClipboard
{
public:
    IncomingClipboard(CliprdrServerContext *channel, bool enableFiles);
    ~IncomingClipboard();
    IncomingClipboard(const IncomingClipboard &) = delete;
    IncomingClipboard &operator=(const IncomingClipboard &) = delete;

    bool negotiated();
    void select(const CLIPRDR_FORMAT_LIST &list);
    void cancel();
    bool receive(const CLIPRDR_FORMAT_DATA_RESPONSE &reply, std::unique_ptr<QMimeData> &data);
    UINT receiveContents(const CLIPRDR_FILE_CONTENTS_RESPONSE *reply);
    void detach();

private:
    struct Format {
        UINT32 id = 0;
        bool files = false;
    };

    void request(Format format);
    void releaseFiles();
    std::unique_ptr<QMimeData> fileUrls(const CLIPRDR_FORMAT_DATA_RESPONSE &reply);

    template<auto Send, typename Packet>
    static UINT forward(CliprdrClientContext *client, const Packet *packet);

    std::mutex m_writeLock;
    CliprdrServerContext *m_channel;
    CliprdrClientContext m_adapter{};
    CliprdrFileContext *m_files = nullptr;
    wClipboard *m_clipboard = nullptr;
    bool m_negotiated = false;
    bool m_selection = false;
    Format m_pending;
    Format m_next;
    bool m_stale = false;
};

}
