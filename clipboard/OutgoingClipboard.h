// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QList>
#include <QUrl>
#include <freerdp/server/cliprdr.h>
#include <memory>
#include <mutex>

namespace KRdp
{

// The offer is replaced on the main thread. The channel thread handles
// locks, enumeration and reads. Changing the selection revokes access.
class OutgoingClipboard
{
public:
    static constexpr UINT32 fileListId = 0xd014;
    bool select(const QList<QUrl> &urls);
    void lock(UINT32 id);
    void unlock(UINT32 id);
    UINT sendList(CliprdrServerContext *channel);
    UINT sendContents(CliprdrServerContext *channel, const CLIPRDR_FILE_CONTENTS_REQUEST &request);

private:
    struct Offer;
    std::shared_ptr<Offer> current();
    std::mutex m_mutex;
    std::shared_ptr<Offer> m_offer;
};
}
