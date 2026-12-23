#pragma once

#include "algo/ColorRangeOps.h"
#include "algo/SelectionOps.h"

#include <QRect>
#include <QSize>
#include <QUuid>

#include <cstdint>
#include <vector>

namespace yh::doc {

class Document;

// 笔刷/仿制图章取样范围（完全对齐 Photoshop 选项栏）
enum class SampleScope {
    CurrentLayer = 0,    // 当前图层
    CurrentAndBelow = 1, // 当前和下方图层（非破坏性修复最常用）
    AllLayers = 2,       // 所有图层
};

// 按需合成得到的视口局部（或导出全量）像素块
struct CompositeBuffer {
    QRect levelRect;                  // 在对应金字塔层级坐标系中的实际覆盖矩形
    QSize levelFullSize;              // 该金字塔层级的总尺寸
    std::size_t mipLevel = 0;         // 使用的金字塔层级 (0 = 1x, 1 = 1/2x, ...)
    double scale = 1.0;               // 1.0 / (2 ^ mipLevel)
    std::vector<std::uint8_t> pixels; // RGBA8_Premul, stride = levelRect.width() * 4

    int width() const noexcept { return levelRect.width(); }
    int height() const noexcept { return levelRect.height(); }
    int bytesPerLine() const noexcept { return levelRect.width() * 4; }
    bool isEmpty() const noexcept { return levelRect.isEmpty() || pixels.empty(); }
};

// Photoshop 级「视口驱动按需多线程合成引擎」：
// - 零常驻全分辨率冗余投影内存（打开 1GB TIF 节省 2GB+ 内存）
// - 渲染与图层操作仅按需合成屏幕可见矩形对应的 Mipmap 层级 (1~2MP)，耗时毫秒级
// - 支持单层零拷贝直读快路径与多层自顶向下不透明遮挡剔除
class DocumentProjection {
public:
    DocumentProjection() = default;

    bool hasVisibleContent(const Document& doc) const noexcept;

    // 合成当前视口可见画布区域（自动按 displayScale 选取各层 COW Mipmap 金字塔层级；可选排除指定图层供卷帘对比）
    CompositeBuffer compositeViewportRegion(
        const Document& doc,
        double displayScale,
        const QRect& visibleCanvasRect,
        const QUuid& excludeLayerId = QUuid()) const;

    // 按指定金字塔层级合成任意矩形区域（供单元测试、校色采样、卷帘对比与导出使用）
    CompositeBuffer compositeLevelRegion(
        const Document& doc,
        std::size_t mipLevel,
        const QRect& levelRect,
        bool applyPostEffects = true,
        bool exactColorGrading = false,
        const QUuid& excludeLayerId = QUuid()) const;

    // 按 Photoshop 取样范围（当前图层 / 当前和下方图层 / 所有图层）合成局部像素块（支持画布外透明填充）
    CompositeBuffer compositeSampleRegion(
        const Document& doc,
        SampleScope scope,
        const QUuid& activeGroupId,
        const QUuid& activeLayerId,
        const QRect& canvasRect) const;

    // 导出全分辨率图像时按需执行 Level-0 多线程合成
    CompositeBuffer compositeFullResolution(const Document& doc) const;

    // 合成全分辨率画布（或当前活动图层）为稀疏分块 PaintDevice（单层无偏移零拷贝快路径，供分层提取使用）
    std::shared_ptr<core::PaintDevice> compositeFullToDevice(
        const Document& doc,
        bool activeLayerOnly = false,
        bool applyPostEffects = true) const;

    // 多线程直读分块零拷贝计算「色彩范围」选区（1GB+ 大图毫秒级完成，全零块跳过、全选块 COW 共享）
    algo::SelectionMaskResult buildColorRangeMask(
        const Document& doc,
        const algo::ColorRangeParams& params,
        algo::SelectionCombineMode combineMode) const;

    static std::size_t chooseMipLevel(const QSize& canvasSize, double displayScale) noexcept;
    static QSize levelSizeForCanvas(const QSize& canvasSize, std::size_t mipLevel) noexcept;
};

} // namespace yh::doc
