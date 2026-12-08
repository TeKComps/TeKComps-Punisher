#include "runtime/gs/ps2_gif_arbiter.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

GifArbiter::GifArbiter(ProcessPacketFn processFn)
    : m_processFn(std::move(processFn))
{
}

bool GifArbiter::isImagePacket(const uint8_t *data, uint32_t sizeBytes)
{
    if (!data || sizeBytes < 16u)
        return false;

    uint64_t tagLo = 0;
    std::memcpy(&tagLo, data, sizeof(tagLo));
    const uint8_t flg = static_cast<uint8_t>((tagLo >> 58) & 0x3u);
    return flg == 2u;
}

void GifArbiter::submit(GifPathId pathId, const uint8_t *data, uint32_t sizeBytes, bool path2DirectHl)
{
    if (!data || sizeBytes < 16 || !m_processFn)
        return;

    if (m_count == m_queue.size())
        m_queue.emplace_back();
    GifArbiterPacket &pkt = m_queue[m_count++];
    pkt.pathId = pathId;
    pkt.path2DirectHl = (pathId == GifPathId::Path2) && path2DirectHl;
    pkt.path3Image = (pathId == GifPathId::Path3) && isImagePacket(data, sizeBytes);
    pkt.data.assign(data, data + sizeBytes); // reuses the slot's buffer: one copy, no allocation once it is big enough
}

void GifArbiter::submitAndDrain(GifPathId pathId, const uint8_t *data, uint32_t sizeBytes, bool path2DirectHl)
{
    static const bool passThrough = []
    { const char *e = std::getenv("TEK_GIF_PASSTHROUGH"); return !(e && *e == '0'); }();
    if (passThrough && m_count == 0u && !m_passing && m_processFn && data && sizeBytes >= 16u)
    {
        m_passing = true;
        m_processFn(pathId, data, sizeBytes);
        m_passing = false;
        drain(); // what the packet's processing queued, as drain() would have handled it in its loop
        return;
    }
    if (m_passing)
    {
        submit(pathId, data, sizeBytes, path2DirectHl); // inside a pass-through packet: after it, in order
        return;
    }
    submit(pathId, data, sizeBytes, path2DirectHl);
    drain();
}

void GifArbiter::drain()
{
    if (!m_processFn)
        return;

    // The GIF serves the paths in the order their data arrives; path priority (PATH1 > PATH2 > PATH3) only decides
    // between transfers that are ready at the same moment, which the queue cannot tell. Sorting the batch by path
    // moved PATH3 packets behind PATH1 / PATH2 ones queued after them — Def Jam Vendetta's notice box (drawn later)
    // then landed on top of its text. Keep the submission order.
    // (a packet the process function submits while this runs is appended and handled in this loop, as before; the
    // vectors may move when the queue grows, their data does not)
    for (size_t i = 0; i < m_count; ++i)
    {
        const uint8_t *bytes = m_queue[i].data.data();
        const uint32_t size = static_cast<uint32_t>(m_queue[i].data.size());
        if (size != 0u)
            m_processFn(m_queue[i].pathId, bytes, size);
    }
    for (size_t i = 0; i < m_count; ++i)
    {
        std::vector<uint8_t> &buf = m_queue[i].data;
        if (buf.capacity() > (8u << 20))
            std::vector<uint8_t>().swap(buf); // don't hold on to a rare huge transfer
        else
            buf.clear();
    }
    m_count = 0u;
}

uint8_t GifArbiter::pathPriority(GifPathId id)
{
    return static_cast<uint8_t>(id);
}
