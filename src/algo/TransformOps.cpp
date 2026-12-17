#include "algo/TransformOps.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <vector>

namespace yh::algo {

namespace {

constexpr double kEps = 1e-10;

bool invert3x3(const Homography3x3& in, Homography3x3& out) noexcept
{
    const auto& a = in.m;
    const double c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1];
    const double c01 = -(a[1][0] * a[2][2] - a[1][2] * a[2][0]);
    const double c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];

    const double c10 = -(a[0][1] * a[2][2] - a[0][2] * a[2][1]);
    const double c11 = a[0][0] * a[2][2] - a[0][2] * a[2][0];
    const double c12 = -(a[0][0] * a[2][1] - a[0][1] * a[2][0]);

    const double c20 = a[0][1] * a[1][2] - a[0][2] * a[1][1];
    const double c21 = -(a[0][0] * a[1][2] - a[0][2] * a[1][0]);
    const double c22 = a[0][0] * a[1][1] - a[0][1] * a[1][0];

    const double det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
    if (std::fabs(det) < kEps) {
        return false;
    }

    const double invDet = 1.0 / det;
    out.m[0][0] = c00 * invDet;
    out.m[0][1] = c10 * invDet;
    out.m[0][2] = c20 * invDet;
    out.m[1][0] = c01 * invDet;
    out.m[1][1] = c11 * invDet;
    out.m[1][2] = c21 * invDet;
    out.m[2][0] = c02 * invDet;
    out.m[2][1] = c12 * invDet;
    out.m[2][2] = c22 * invDet;
    return true;
}

Homography3x3 multiply3x3(const Homography3x3& lhs, const Homography3x3& rhs) noexcept
{
    Homography3x3 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            r.m[i][j] = lhs.m[i][0] * rhs.m[0][j]
                + lhs.m[i][1] * rhs.m[1][j]
                + lhs.m[i][2] * rhs.m[2][j];
        }
    }
    return r;
}

inline int floorDivTile(int v) noexcept
{
    const int q = v / core::kTileSize;
    const int r = v % core::kTileSize;
    return (r < 0) ? (q - 1) : q;
}

struct TileAlphaCache {
    const core::PaintDevice& dev;
    QRect validBounds;
    int cachedTx = INT_MIN;
    int cachedTy = INT_MIN;
    std::shared_ptr<const core::Tile> tile;

    inline std::uint8_t sample(int x, int y) noexcept
    {
        if (x < validBounds.left() || x > validBounds.right()
            || y < validBounds.top() || y > validBounds.bottom()) {
            return 0;
        }
        const int tx = floorDivTile(x);
        const int ty = floorDivTile(y);
        if (tx != cachedTx || ty != cachedTy) {
            cachedTx = tx;
            cachedTy = ty;
            tile = dev.tileForRead({tx, ty});
        }
        if (!tile) {
            return 0;
        }
        const int lx = x - tx * core::kTileSize;
        const int ly = y - ty * core::kTileSize;
        return tile->data()[static_cast<std::size_t>(ly) * core::kTileSize + static_cast<std::size_t>(lx)];
    }
};

struct TileRgbaCache {
    const core::PaintDevice& dev;
    QRect validBounds;
    int cachedTx = INT_MIN;
    int cachedTy = INT_MIN;
    std::shared_ptr<const core::Tile> tile;

    inline void sample(int x, int y, double outRgba[4]) noexcept
    {
        if (x < validBounds.left() || x > validBounds.right()
            || y < validBounds.top() || y > validBounds.bottom()) {
            outRgba[0] = outRgba[1] = outRgba[2] = outRgba[3] = 0.0;
            return;
        }
        const int tx = floorDivTile(x);
        const int ty = floorDivTile(y);
        if (tx != cachedTx || ty != cachedTy) {
            cachedTx = tx;
            cachedTy = ty;
            tile = dev.tileForRead({tx, ty});
        }
        if (!tile) {
            outRgba[0] = outRgba[1] = outRgba[2] = outRgba[3] = 0.0;
            return;
        }
        const int lx = x - tx * core::kTileSize;
        const int ly = y - ty * core::kTileSize;
        const std::uint8_t* p = tile->data() + (static_cast<std::size_t>(ly) * core::kTileSize + static_cast<std::size_t>(lx)) * 4U;
        outRgba[0] = static_cast<double>(p[0]);
        outRgba[1] = static_cast<double>(p[1]);
        outRgba[2] = static_cast<double>(p[2]);
        outRgba[3] = static_cast<double>(p[3]);
    }
};

} // namespace

QRectF Quad2D::boundingRect() const noexcept
{
    double minX = corners[0].x();
    double maxX = corners[0].x();
    double minY = corners[0].y();
    double maxY = corners[0].y();
    for (int i = 1; i < 4; ++i) {
        minX = std::min(minX, corners[i].x());
        maxX = std::max(maxX, corners[i].x());
        minY = std::min(minY, corners[i].y());
        maxY = std::max(maxY, corners[i].y());
    }
    return QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
}

QPointF Quad2D::center() const noexcept
{
    return (corners[0] + corners[1] + corners[2] + corners[3]) * 0.25;
}

bool Quad2D::isConvexAndValid(double minAreaPx) const noexcept
{
    // 校验四条边叉积同号（严格凸四边形）且面积大于阈值，防止透视自交奇异
    double firstSign = 0.0;
    double area2 = 0.0;
    for (int i = 0; i < 4; ++i) {
        const QPointF& a = corners[i];
        const QPointF& b = corners[(i + 1) & 3];
        const QPointF& c = corners[(i + 2) & 3];
        const double cross = (b.x() - a.x()) * (c.y() - b.y()) - (b.y() - a.y()) * (c.x() - b.x());
        if (std::fabs(cross) < 1e-4) {
            return false;
        }
        if (firstSign == 0.0) {
            firstSign = cross;
        } else if ((cross > 0.0) != (firstSign > 0.0)) {
            return false;
        }
        area2 += a.x() * b.y() - b.x() * a.y();
    }
    return (std::fabs(area2) * 0.5) >= minAreaPx;
}

bool Quad2D::containsPoint(const QPointF& pt) const noexcept
{
    // 射线法（支持任意简单四边形，含翻转后的镜像四边形）
    bool inside = false;
    for (int i = 0, j = 3; i < 4; j = i++) {
        const double xi = corners[i].x();
        const double yi = corners[i].y();
        const double xj = corners[j].x();
        const double yj = corners[j].y();
        const bool intersect = ((yi > pt.y()) != (yj > pt.y()))
            && (pt.x() < (xj - xi) * (pt.y() - yi) / ((yj - yi) + 1e-18) + xi);
        if (intersect) {
            inside = !inside;
        }
    }
    return inside;
}

bool Homography3x3::mapPoint(const QPointF& pt, QPointF& out) const noexcept
{
    const double w = m[2][0] * pt.x() + m[2][1] * pt.y() + m[2][2];
    if (std::fabs(w) < kEps) {
        return false;
    }
    const double invW = 1.0 / w;
    out.setX((m[0][0] * pt.x() + m[0][1] * pt.y() + m[0][2]) * invW);
    out.setY((m[1][0] * pt.x() + m[1][1] * pt.y() + m[1][2]) * invW);
    return true;
}

bool computeUnitSquareToQuad(
    const Quad2D& dstQuad,
    Homography3x3& unitToDstOut,
    Homography3x3& dstToUnitOut) noexcept
{
    const double x0 = dstQuad.corners[0].x();
    const double y0 = dstQuad.corners[0].y();
    const double x1 = dstQuad.corners[1].x();
    const double y1 = dstQuad.corners[1].y();
    const double x2 = dstQuad.corners[2].x();
    const double y2 = dstQuad.corners[2].y();
    const double x3 = dstQuad.corners[3].x();
    const double y3 = dstQuad.corners[3].y();

    const double dx1 = x1 - x2;
    const double dx2 = x3 - x2;
    const double dx3 = x0 - x1 + x2 - x3;
    const double dy1 = y1 - y2;
    const double dy2 = y3 - y2;
    const double dy3 = y0 - y1 + y2 - y3;

    Homography3x3 h;
    if (std::fabs(dx3) < kEps && std::fabs(dy3) < kEps) {
        // 仿射特例（缩放 / 旋转 / 平移 / 斜切），避免除零并达到机器精度
        h.m[0][0] = x1 - x0;
        h.m[0][1] = x2 - x1;
        h.m[0][2] = x0;
        h.m[1][0] = y1 - y0;
        h.m[1][1] = y2 - y1;
        h.m[1][2] = y0;
        h.m[2][0] = 0.0;
        h.m[2][1] = 0.0;
        h.m[2][2] = 1.0;
    } else {
        const double det = dx1 * dy2 - dx2 * dy1;
        if (std::fabs(det) < kEps) {
            return false;
        }
        const double g = (dx3 * dy2 - dx2 * dy3) / det;
        const double hh = (dx1 * dy3 - dx3 * dy1) / det;

        h.m[0][0] = x1 - x0 + g * x1;
        h.m[0][1] = x3 - x0 + hh * x3;
        h.m[0][2] = x0;
        h.m[1][0] = y1 - y0 + g * y1;
        h.m[1][1] = y3 - y0 + hh * y3;
        h.m[1][2] = y0;
        h.m[2][0] = g;
        h.m[2][1] = hh;
        h.m[2][2] = 1.0;
    }

    Homography3x3 inv;
    if (!invert3x3(h, inv)) {
        return false;
    }

    unitToDstOut = h;
    dstToUnitOut = inv;
    return true;
}

bool computeRectToQuadHomography(
    const QRectF& srcRect,
    const Quad2D& dstQuad,
    Homography3x3& srcToDstOut,
    Homography3x3& dstToSrcOut) noexcept
{
    if (srcRect.width() < 1e-6 || srcRect.height() < 1e-6) {
        return false;
    }

    Homography3x3 unitToDst;
    Homography3x3 dstToUnit;
    if (!computeUnitSquareToQuad(dstQuad, unitToDst, dstToUnit)) {
        return false;
    }

    // src -> unit: u = (x - rx) / rw, v = (y - ry) / rh
    Homography3x3 srcToUnit;
    srcToUnit.m[0][0] = 1.0 / srcRect.width();
    srcToUnit.m[0][2] = -srcRect.left() / srcRect.width();
    srcToUnit.m[1][1] = 1.0 / srcRect.height();
    srcToUnit.m[1][2] = -srcRect.top() / srcRect.height();

    // unit -> src: x = rx + u * rw, y = ry + v * rh
    Homography3x3 unitToSrc;
    unitToSrc.m[0][0] = srcRect.width();
    unitToSrc.m[0][2] = srcRect.left();
    unitToSrc.m[1][1] = srcRect.height();
    unitToSrc.m[1][2] = srcRect.top();

    srcToDstOut = multiply3x3(unitToDst, srcToUnit);
    dstToSrcOut = multiply3x3(unitToSrc, dstToUnit);
    return true;
}

SelectionMaskResult warpSelectionMask(
    const core::PaintDevice& srcMask,
    const QRect& srcBounds,
    const Quad2D& dstQuad,
    const QSize& canvasSize)
{
    SelectionMaskResult result;
    result.maskDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);

    if (srcBounds.isEmpty() || !canvasSize.isValid() || canvasSize.isEmpty()) {
        return result;
    }

    Homography3x3 unitToDst;
    Homography3x3 dstToUnit;
    if (!computeUnitSquareToQuad(dstQuad, unitToDst, dstToUnit)) {
        return result;
    }

    const QRect canvasRect(QPoint(0, 0), canvasSize);
    const QRectF rawBounds = dstQuad.boundingRect();
    const QRect dstRect = QRect(
                              QPoint(static_cast<int>(std::floor(rawBounds.left())) - 1,
                                     static_cast<int>(std::floor(rawBounds.top())) - 1),
                              QPoint(static_cast<int>(std::ceil(rawBounds.right())) + 1,
                                     static_cast<int>(std::ceil(rawBounds.bottom())) + 1))
                              .intersected(canvasRect);
    if (dstRect.isEmpty()) {
        return result;
    }

    const double srcW = static_cast<double>(srcBounds.width());
    const double srcH = static_cast<double>(srcBounds.height());
    const double srcLeft = static_cast<double>(srcBounds.left());
    const double srcTop = static_cast<double>(srcBounds.top());
    const double uPad = 0.6 / srcW;
    const double vPad = 0.6 / srcH;

    // 校验四顶点在逆矩阵中的 w 符号方向（过滤极端透视下位于视平面背面的无效像素）
    const QPointF centerPt = dstQuad.center();
    const double centerW = dstToUnit.m[2][0] * centerPt.x() + dstToUnit.m[2][1] * centerPt.y() + dstToUnit.m[2][2];
    const double wSign = (centerW >= 0.0) ? 1.0 : -1.0;

    constexpr int kBandH = core::kTileSize;
    const int dstW = dstRect.width();
    std::vector<std::uint8_t> bandBuf(static_cast<std::size_t>(dstW) * kBandH);
    TileAlphaCache sampler{srcMask, srcBounds};

    int minX = INT_MAX;
    int minY = INT_MAX;
    int maxX = INT_MIN;
    int maxY = INT_MIN;

    for (int y0 = dstRect.top(); y0 <= dstRect.bottom(); y0 += kBandH) {
        const int h = std::min(kBandH, dstRect.bottom() - y0 + 1);
        std::fill(bandBuf.begin(), bandBuf.begin() + static_cast<std::size_t>(dstW) * h, 0);
        bool bandHasNonZero = false;

        for (int row = 0; row < h; ++row) {
            const int dy = y0 + row;
            const double py = static_cast<double>(dy) + 0.5;
            std::uint8_t* outRow = bandBuf.data() + static_cast<std::size_t>(row) * dstW;

            const double baseU = dstToUnit.m[0][1] * py + dstToUnit.m[0][2];
            const double baseV = dstToUnit.m[1][1] * py + dstToUnit.m[1][2];
            const double baseW = dstToUnit.m[2][1] * py + dstToUnit.m[2][2];

            for (int col = 0; col < dstW; ++col) {
                const int dx = dstRect.left() + col;
                const double px = static_cast<double>(dx) + 0.5;

                const double w = dstToUnit.m[2][0] * px + baseW;
                if (w * wSign <= 1e-7) {
                    continue;
                }
                const double invW = 1.0 / w;
                const double u = (dstToUnit.m[0][0] * px + baseU) * invW;
                if (u < -uPad || u > 1.0 + uPad) {
                    continue;
                }
                const double v = (dstToUnit.m[1][0] * px + baseV) * invW;
                if (v < -vPad || v > 1.0 + vPad) {
                    continue;
                }

                const double sx = srcLeft + u * srcW - 0.5;
                const double sy = srcTop + v * srcH - 0.5;
                const int ix = static_cast<int>(std::floor(sx));
                const int iy = static_cast<int>(std::floor(sy));
                const double fx = sx - static_cast<double>(ix);
                const double fy = sy - static_cast<double>(iy);

                const double a00 = static_cast<double>(sampler.sample(ix, iy));
                const double a10 = static_cast<double>(sampler.sample(ix + 1, iy));
                const double a01 = static_cast<double>(sampler.sample(ix, iy + 1));
                const double a11 = static_cast<double>(sampler.sample(ix + 1, iy + 1));

                const double top = a00 + (a10 - a00) * fx;
                const double bot = a01 + (a11 - a01) * fx;
                const int val = std::clamp(static_cast<int>(std::lround(top + (bot - top) * fy)), 0, 255);
                if (val > 0) {
                    outRow[col] = static_cast<std::uint8_t>(val);
                    bandHasNonZero = true;
                    minX = std::min(minX, dx);
                    maxX = std::max(maxX, dx);
                    minY = std::min(minY, dy);
                    maxY = std::max(maxY, dy);
                }
            }
        }

        if (bandHasNonZero) {
            result.maskDevice->writeRect(QRect(dstRect.left(), y0, dstW, h), bandBuf.data(), dstW);
        }
    }

    if (minX <= maxX && minY <= maxY) {
        result.bounds = QRect(QPoint(minX, minY), QPoint(maxX, maxY));
    }
    return result;
}

WarpRgbaResult warpRgbaPaintDevice(
    const core::PaintDevice& srcDevice,
    const QRect& srcBounds,
    const Quad2D& dstQuad,
    const QRect& clipBounds)
{
    WarpRgbaResult result;
    result.device = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);

    if (srcBounds.isEmpty()) {
        return result;
    }

    Homography3x3 unitToDst;
    Homography3x3 dstToUnit;
    if (!computeUnitSquareToQuad(dstQuad, unitToDst, dstToUnit)) {
        return result;
    }

    const QRectF rawBounds = dstQuad.boundingRect();
    QRect dstRect(
        QPoint(static_cast<int>(std::floor(rawBounds.left())) - 1,
               static_cast<int>(std::floor(rawBounds.top())) - 1),
        QPoint(static_cast<int>(std::ceil(rawBounds.right())) + 1,
               static_cast<int>(std::ceil(rawBounds.bottom())) + 1));
    if (clipBounds.isValid() && !clipBounds.isEmpty()) {
        dstRect = dstRect.intersected(clipBounds);
    }
    // 防止用户拖出极端无限透视导致 OOM，限制最大边界
    constexpr int kMaxWarpSpan = 32768;
    if (dstRect.isEmpty() || dstRect.width() > kMaxWarpSpan || dstRect.height() > kMaxWarpSpan) {
        return result;
    }

    const double srcW = static_cast<double>(srcBounds.width());
    const double srcH = static_cast<double>(srcBounds.height());
    const double srcLeft = static_cast<double>(srcBounds.left());
    const double srcTop = static_cast<double>(srcBounds.top());
    const double uPad = 0.6 / srcW;
    const double vPad = 0.6 / srcH;

    const QPointF centerPt = dstQuad.center();
    const double centerW = dstToUnit.m[2][0] * centerPt.x() + dstToUnit.m[2][1] * centerPt.y() + dstToUnit.m[2][2];
    const double wSign = (centerW >= 0.0) ? 1.0 : -1.0;

    constexpr int kBandH = core::kTileSize;
    const int dstW = dstRect.width();
    std::vector<std::uint8_t> bandBuf(static_cast<std::size_t>(dstW) * kBandH * 4U);
    TileRgbaCache sampler{srcDevice, srcBounds};

    int minX = INT_MAX;
    int minY = INT_MAX;
    int maxX = INT_MIN;
    int maxY = INT_MIN;

    for (int y0 = dstRect.top(); y0 <= dstRect.bottom(); y0 += kBandH) {
        const int h = std::min(kBandH, dstRect.bottom() - y0 + 1);
        std::fill(bandBuf.begin(), bandBuf.begin() + static_cast<std::size_t>(dstW) * h * 4U, 0);
        bool bandHasNonZero = false;

        for (int row = 0; row < h; ++row) {
            const int dy = y0 + row;
            const double py = static_cast<double>(dy) + 0.5;
            std::uint8_t* outRow = bandBuf.data() + static_cast<std::size_t>(row) * dstW * 4U;

            const double baseU = dstToUnit.m[0][1] * py + dstToUnit.m[0][2];
            const double baseV = dstToUnit.m[1][1] * py + dstToUnit.m[1][2];
            const double baseW = dstToUnit.m[2][1] * py + dstToUnit.m[2][2];

            for (int col = 0; col < dstW; ++col) {
                const int dx = dstRect.left() + col;
                const double px = static_cast<double>(dx) + 0.5;

                const double w = dstToUnit.m[2][0] * px + baseW;
                if (w * wSign <= 1e-7) {
                    continue;
                }
                const double invW = 1.0 / w;
                const double u = (dstToUnit.m[0][0] * px + baseU) * invW;
                if (u < -uPad || u > 1.0 + uPad) {
                    continue;
                }
                const double v = (dstToUnit.m[1][0] * px + baseV) * invW;
                if (v < -vPad || v > 1.0 + vPad) {
                    continue;
                }

                const double sx = srcLeft + u * srcW - 0.5;
                const double sy = srcTop + v * srcH - 0.5;
                const int ix = static_cast<int>(std::floor(sx));
                const int iy = static_cast<int>(std::floor(sy));
                const double fx = sx - static_cast<double>(ix);
                const double fy = sy - static_cast<double>(iy);
                const double w00 = (1.0 - fx) * (1.0 - fy);
                const double w10 = fx * (1.0 - fy);
                const double w01 = (1.0 - fx) * fy;
                const double w11 = fx * fy;

                double c00[4], c10[4], c01[4], c11[4];
                sampler.sample(ix, iy, c00);
                sampler.sample(ix + 1, iy, c10);
                sampler.sample(ix, iy + 1, c01);
                sampler.sample(ix + 1, iy + 1, c11);

                const double a = c00[3] * w00 + c10[3] * w10 + c01[3] * w01 + c11[3] * w11;
                const int ai = std::clamp(static_cast<int>(std::lround(a)), 0, 255);
                if (ai == 0) {
                    continue;
                }

                const int ri = std::clamp(static_cast<int>(std::lround(c00[0] * w00 + c10[0] * w10 + c01[0] * w01 + c11[0] * w11)), 0, ai);
                const int gi = std::clamp(static_cast<int>(std::lround(c00[1] * w00 + c10[1] * w10 + c01[1] * w01 + c11[1] * w11)), 0, ai);
                const int bi = std::clamp(static_cast<int>(std::lround(c00[2] * w00 + c10[2] * w10 + c01[2] * w01 + c11[2] * w11)), 0, ai);

                outRow[col * 4 + 0] = static_cast<std::uint8_t>(ri);
                outRow[col * 4 + 1] = static_cast<std::uint8_t>(gi);
                outRow[col * 4 + 2] = static_cast<std::uint8_t>(bi);
                outRow[col * 4 + 3] = static_cast<std::uint8_t>(ai);
                bandHasNonZero = true;
                minX = std::min(minX, dx);
                maxX = std::max(maxX, dx);
                minY = std::min(minY, dy);
                maxY = std::max(maxY, dy);
            }
        }

        if (bandHasNonZero) {
            result.device->writeRect(QRect(dstRect.left(), y0, dstW, h), bandBuf.data(), dstW * 4);
        }
    }

    if (minX <= maxX && minY <= maxY) {
        result.bounds = QRect(QPoint(minX, minY), QPoint(maxX, maxY));
    }
    return result;
}

} // namespace yh::algo
