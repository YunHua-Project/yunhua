#pragma once

#include "core/PaintDevice.h"

#include <QPointF>
#include <QRect>
#include <QSize>

#include <cstdint>
#include <memory>
#include <vector>

namespace yh::algo {

enum class SelectionCombineMode {
    Replace = 0, // 新选区
    Add,         // 添加到选区 (Shift)
    Subtract,    // 从选区减去 (Alt)
    Intersect,   // 与选区交叉 (Shift + Alt)
};

struct SelectionMaskResult {
    std::shared_ptr<core::PaintDevice> maskDevice;
    QRect bounds;
};

// 将闭合多边形按 4x4 超采样抗锯齿（或硬边）栅格化并应用可分离高斯羽化，再与现有选区执行布尔运算
SelectionMaskResult buildPolygonSelectionMask(
    const core::PaintDevice* existingMask,
    const QRect& existingBounds,
    const std::vector<QPointF>& polygon,
    const QSize& canvasSize,
    SelectionCombineMode mode,
    bool antiAlias,
    int featherRadiusPx);

// 全选（采用单 Tile COW 共享，1GB 级画布仅占 ~16KB 内存）
SelectionMaskResult buildFullSelectionMask(const QSize& canvasSize);

// 反选（对空分块共享全白 COW Tile，超大图毫秒级完成）
SelectionMaskResult invertSelectionMask(
    const core::PaintDevice* existingMask,
    const QSize& canvasSize);

// 对现有选区应用可分离高斯羽化
SelectionMaskResult featherSelectionMask(
    const core::PaintDevice* existingMask,
    const QRect& existingBounds,
    const QSize& canvasSize,
    int featherRadiusPx);

// 磁性套索边缘吸附：在局部 RGBA8 块内计算 Sobel 梯度幅值，返回最强高对比边缘点
QPointF snapToStrongestEdge(
    const std::uint8_t* patchRgba8,
    int patchWidth,
    int patchHeight,
    int patchStrideBytes,
    const QPoint& patchOriginCanvas,
    const QPointF& cursorCanvas,
    int searchRadiusPx,
    double contrastThreshold = 28.0);

} // namespace yh::algo
