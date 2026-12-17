#include "core/Tile.h"

#include <algorithm>
#include <atomic>

namespace yh::core {

namespace {

std::uint64_t nextTileContentId() noexcept
{
    static std::atomic<std::uint64_t> s_counter{1};
    return s_counter.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

Tile::Tile(PixelFormat format, bool zeroInit)
    : m_format(format)
    , m_contentId(nextTileContentId())
{
    const std::size_t bytes = tileByteSize(format);
    if (zeroInit) {
        m_data.assign(bytes, 0);
    } else {
        m_data.resize(bytes);
    }
}

void Tile::recomputeOpacityFlag() noexcept
{
    if (m_format != PixelFormat::Rgba8Premul) {
        m_fullyOpaque = false;
        return;
    }
    const std::uint8_t* p = m_data.data();
    for (int i = 0; i < kTilePixelCount; ++i) {
        if (p[i * 4 + 3] != 255) {
            m_fullyOpaque = false;
            return;
        }
    }
    m_fullyOpaque = true;
}

void Tile::bumpContentId() noexcept
{
    m_contentId = nextTileContentId();
}

void Tile::clear() noexcept
{
    std::fill(m_data.begin(), m_data.end(), static_cast<std::uint8_t>(0));
    m_fullyOpaque = false;
    bumpContentId();
}

std::shared_ptr<Tile> Tile::clone() const
{
    auto copy = std::make_shared<Tile>(m_format, false);
    copy->m_data = m_data;
    copy->m_fullyOpaque = m_fullyOpaque;
    return copy;
}

} // namespace yh::core
