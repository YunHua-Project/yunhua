#pragma once

#include "core/PixelFormat.h"
#include "core/Tile.h"

#include <QRect>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>

namespace yh::core {

// 稀疏分块像素画布设备，支持 Copy-on-Write (COW) 图层复制与按需局部读写
class PaintDevice {
public:
    explicit PaintDevice(PixelFormat format = PixelFormat::Rgba8Premul);

    PixelFormat format() const noexcept { return m_format; }

    // 预分配哈希桶数量（加载大图前调用可避免数万次插入反复 rehash）
    void reserveTiles(std::size_t tileCount);

    // 只读访问：若分块未分配返回 nullptr（代表全透明/零值）
    std::shared_ptr<const Tile> tileForRead(TileCoord coord) const;

    // 写入访问：若该 Tile 被多方共享 (use_count > 1) 则触发 Copy-on-Write 克隆
    std::shared_ptr<Tile> tileForWrite(TileCoord coord, bool zeroInitNew = true);

    // 替换指定分块（供 Undo/Redo TileTransaction 与多线程批量构块使用）
    void setTile(TileCoord coord, std::shared_ptr<Tile> tile);

    // O(N_tiles) 浅拷贝：仅增加 shared_ptr 引用计数，不复制任何像素数据
    std::shared_ptr<PaintDevice> cloneShallow() const;

    // 块级像素写入与读取（自动按 64x64 分块切分，全透明分块自动稀疏跳过）
    void writeRect(const QRect& rect, const std::uint8_t* srcData, int srcStrideBytes);
    void readRect(const QRect& rect, std::uint8_t* dstData, int dstStrideBytes) const;
    void copyFromPixels(int width, int height, const std::uint8_t* srcData, int srcStrideBytes);

    // 直接从稀疏分块下采样生成小尺寸缩略图
    void renderThumbnailRgba8(
        const QRect& canvasRect,
        int thumbWidth,
        int thumbHeight,
        std::uint8_t* dstRgba8,
        int dstStrideBytes) const;

    std::size_t allocatedTileCount() const noexcept { return m_tiles.size(); }
    std::size_t allocatedBytes() const noexcept { return m_tiles.size() * tileByteSize(m_format); }

    template <typename Fn>
    void forEachTile(Fn&& fn) const
    {
        for (const auto& [coord, tile] : m_tiles) {
            if (tile) {
                fn(coord, tile);
            }
        }
    }

    QRect exactBounds() const;
    void clear();

    static TileCoord pixelToTile(int px, int py) noexcept;

private:
    PixelFormat m_format;
    std::unordered_map<TileCoord, std::shared_ptr<Tile>, TileCoordHash> m_tiles;
};

} // namespace yh::core
