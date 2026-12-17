#pragma once

#include "core/PaintDevice.h"

#include <QRect>
#include <QSize>

#include <memory>
#include <vector>

namespace yh::core {

// 每图层独立的多级分块 Mipmap 金字塔（全层级支持 COW 零拷贝共享）
// - Level 0 即原始像素分块设备 (1x)
// - Level k (k >= 1) 为 1/(2^k) 分辨率分块设备，按需在脏区域上多线程增量更新
// - 使 1GB 级大图在缩放查看、图层复制、开关可见性、拖动时仅需合成屏幕可见区 (1~2MP)
class TiledPyramid {
public:
    explicit TiledPyramid(std::shared_ptr<PaintDevice> level0);

    std::shared_ptr<const PaintDevice> baseDeviceForRead() const noexcept { return m_levels[0]; }
    std::shared_ptr<PaintDevice> baseDeviceForWrite();
    std::size_t levelCount() const noexcept { return m_levels.size(); }
    QSize baseSize() const noexcept { return m_baseSize; }

    std::shared_ptr<const PaintDevice> deviceAtLevel(std::size_t level) const;
    QSize sizeAtLevel(std::size_t level) const noexcept;
    double scaleAtLevel(std::size_t level) const noexcept;

    // 根据当前显示倍率选择最优金字塔层级（0 = 原始分辨率）
    std::size_t levelForScale(double displayScale) const noexcept;

    // 多线程重建整张金字塔或局部脏矩形（打开大图 / 笔刷落笔后调用）
    void rebuildAll(const QSize& baseSize);
    void updateDirtyRect(const QSize& baseSize, const QRect& dirtyLevel0Rect);

    // O(N_tiles) 全层级 COW 浅拷贝，复制 1GB 图层仅共享指针，耗时毫秒级、零额外像素内存
    std::shared_ptr<TiledPyramid> cloneShallow() const;

    // 毫秒级从最小金字塔层生成高质量抗锯齿缩略图
    void renderFastThumbnailRgba8(
        const QSize& canvasSize,
        int thumbWidth,
        int thumbHeight,
        std::uint8_t* dstRgba8,
        int dstStrideBytes) const;

private:
    void ensureLevelSizes(const QSize& baseSize);

    QSize m_baseSize;
    std::vector<std::shared_ptr<PaintDevice>> m_levels;
    std::vector<QSize> m_levelSizes;
};

} // namespace yh::core
