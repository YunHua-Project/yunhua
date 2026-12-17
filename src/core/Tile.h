#pragma once

#include "core/PixelFormat.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace yh::core {

struct TileCoord {
    int x = 0;
    int y = 0;

    bool operator==(const TileCoord& other) const noexcept
    {
        return x == other.x && y == other.y;
    }
    bool operator!=(const TileCoord& other) const noexcept { return !(*this == other); }
};

struct TileCoordHash {
    std::size_t operator()(const TileCoord& coord) const noexcept
    {
        const auto hx = std::hash<int>{}(coord.x);
        const auto hy = std::hash<int>{}(coord.y);
        return hx ^ (hy + 0x9e3779b97f4a7c15ULL + (hx << 6) + (hx >> 2));
    }
};

// 固定 64x64 像素分块，配合 std::shared_ptr 实现 Copy-on-Write 零拷贝共享
class Tile {
public:
    explicit Tile(PixelFormat format = PixelFormat::Rgba8Premul, bool zeroInit = true);

    PixelFormat format() const noexcept { return m_format; }
    std::size_t byteSize() const noexcept { return m_data.size(); }
    std::size_t bytesPerRow() const noexcept { return static_cast<std::size_t>(kTileSize) * bytesPerPixel(m_format); }

    std::uint8_t* data() noexcept { return m_data.data(); }
    const std::uint8_t* data() const noexcept { return m_data.data(); }

    // 不透明快路径标记（供合成器执行自顶向下遮挡剔除，跳过被完全遮挡的下层分块）
    bool isFullyOpaque() const noexcept { return m_fullyOpaque; }
    void setFullyOpaque(bool opaque) noexcept { m_fullyOpaque = opaque; }
    void recomputeOpacityFlag() noexcept;

    // 单调递增内容版本号（每次新建/克隆/写入递增，供工程增量保存精准跳过未变更分块）
    std::uint64_t contentId() const noexcept { return m_contentId; }
    void bumpContentId() noexcept;

    void clear() noexcept;
    std::shared_ptr<Tile> clone() const;

private:
    PixelFormat m_format;
    std::vector<std::uint8_t> m_data;
    bool m_fullyOpaque = false;
    std::uint64_t m_contentId = 0;
};

} // namespace yh::core
