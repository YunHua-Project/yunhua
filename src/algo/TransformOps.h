#pragma once

#include "algo/SelectionOps.h"
#include "core/PaintDevice.h"

#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QSize>

#include <array>
#include <cstdint>
#include <memory>

namespace yh::algo {

// 四角点顺序统一为顺时针：[0]=左上(TL), [1]=右上(TR), [2]=右下(BR), [3]=左下(BL)
struct Quad2D {
    std::array<QPointF, 4> corners{};

    static Quad2D fromRect(const QRectF& rect) noexcept
    {
        return Quad2D{{
            rect.topLeft(),
            rect.topRight(),
            rect.bottomRight(),
            rect.bottomLeft(),
        }};
    }

    QRectF boundingRect() const noexcept;
    QPointF center() const noexcept;
    bool isConvexAndValid(double minAreaPx = 4.0) const noexcept;
    bool containsPoint(const QPointF& pt) const noexcept;
};

// 3x3 齐次透视单应矩阵（无 Qt6::Gui 依赖，支持自由缩放、旋转、斜切与四点任意透视扭曲）
struct Homography3x3 {
    double m[3][3] = {
        {1.0, 0.0, 0.0},
        {0.0, 1.0, 0.0},
        {0.0, 0.0, 1.0},
    };

    bool mapPoint(const QPointF& pt, QPointF& out) const noexcept;
};

// 计算从单位正方形 [0,1]x[0,1] 到目标四边形的精确单应矩阵及其逆矩阵
bool computeUnitSquareToQuad(
    const Quad2D& dstQuad,
    Homography3x3& unitToDstOut,
    Homography3x3& dstToUnitOut) noexcept;

// 计算源矩形 srcRect 到目标四边形 dstQuad 的精确正/逆单应矩阵
bool computeRectToQuadHomography(
    const QRectF& srcRect,
    const Quad2D& dstQuad,
    Homography3x3& srcToDstOut,
    Homography3x3& dstToSrcOut) noexcept;

// 扭曲选区蒙版（对应 PS: 选择 -> 变换选区 -> 扭曲）：双线性采样保留羽化/抗锯齿边缘
SelectionMaskResult warpSelectionMask(
    const core::PaintDevice& srcMask,
    const QRect& srcBounds,
    const Quad2D& dstQuad,
    const QSize& canvasSize);

struct WarpRgbaResult {
    std::shared_ptr<core::PaintDevice> device;
    QRect bounds;
};

// 扭曲/自由变换预乘 RGBA8 像素分块设备（双线性线性预乘插值，无暗边伪影，稀疏写块不分配空块）
WarpRgbaResult warpRgbaPaintDevice(
    const core::PaintDevice& srcDevice,
    const QRect& srcBounds,
    const Quad2D& dstQuad,
    const QRect& clipBounds = QRect());

} // namespace yh::algo
