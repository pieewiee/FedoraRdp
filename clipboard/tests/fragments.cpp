// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the installed FreeRDP server's reassembler without a live RDP session.
#include <freerdp/utils/channel_pdu_tracker.h>
#include <winpr/wtsapi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace
{
struct Channel {
    std::vector<BYTE> bytes;
    size_t offset = 0;
};

// WTSProcessChannelData in libfreerdp/core/server.c writes a per-chunk
// length, even when the original clipboard PDU spans multiple reads.
BOOL WINAPI readChunk(HANDLE handle, ULONG, PCHAR buffer, ULONG capacity, PULONG size)
{
    auto &channel = *static_cast<Channel *>(handle);
    const auto remaining = channel.bytes.size() - channel.offset;
    const auto count = std::min<size_t>(remaining, CHANNEL_CHUNK_LENGTH);
    if (!count || capacity < sizeof(CHANNEL_PDU_HEADER) + count) {
        return FALSE;
    }
    CHANNEL_PDU_HEADER header{};
    header.length = static_cast<UINT32>(count);
    header.flags = (channel.offset == 0 ? CHANNEL_FLAG_FIRST : 0) | (remaining == count ? CHANNEL_FLAG_LAST : 0);
    std::memcpy(buffer, &header, sizeof(header));
    std::memcpy(buffer + sizeof(header), channel.bytes.data() + channel.offset, count);
    channel.offset += count;
    *size = sizeof(header) + count;
    return TRUE;
}

bool check(ChannelPduTracker *tracker, Channel &channel, size_t size)
{
    channel.offset = 0;
    channel.bytes.resize(size);
    for (size_t i = 0; i < size; ++i) {
        channel.bytes[i] = static_cast<BYTE>(i % 251);
    }
    while (channel.offset < size) {
        BOOL ok = FALSE;
        auto *packet = ChannelPduTracker_poll(tracker, &ok);
        if (packet) {
            const bool valid = ok && channel.offset == size && Stream_Length(packet) == size
                && Stream_GetPosition(packet) == 0 && std::memcmp(Stream_Buffer(packet), channel.bytes.data(), size) == 0;
            Stream_Release(packet);
            return valid;
        }
        if (!ok) {
            return false;
        }
    }
    return false;
}
}

int main()
{
    WtsApiFunctionTable api{};
    api.pVirtualChannelRead = readChunk;
    if (!WTSRegisterWtsApiFunctionTable(&api)) {
        return 2;
    }
    Channel channel;
    std::unique_ptr<ChannelPduTracker, decltype(&ChannelPduTracker_free)> tracker(ChannelPduTracker_new(&channel), ChannelPduTracker_free);
    if (!tracker) {
        return 2;
    }
    // Boundary cases, a three-entry file list, observed short final chunks,
    // a 64 KiB file response, then a short message on the same channel.
    for (const size_t size : {12, 1600, 3200, 3060, 1601, 8 + 4 + 3 * 592, 2792, 1964, 3082, 12 + 65536, 16}) {
        if (!check(tracker.get(), channel, size)) {
            std::fprintf(stderr, "FreeRDP failed to reassemble %zu bytes at offset %zu\n", size, channel.offset);
            return 1;
        }
    }
    std::puts("FreeRDP clipboard fragment tests passed");
}
