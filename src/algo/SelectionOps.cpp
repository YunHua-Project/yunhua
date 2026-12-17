#include "algo/SelectionOps.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yh::algo {

namespace {

std::vector<float> makeGaussianKernel(int radius, float sigma)
{
    std::vector<float> kernel(static_cast<std::size_t>(radius * 2 + 1));
    const float inv2Sigma2 = 1.0f / (2.0f * sigma * sigma);
    float sum = 0.0f;
    for (int i = -radius; i <= radius; ++i) {
        const float w = std::exp(-static_cast<float>(i * i) * inv2Sigma2);
        kernel[static_cast<std::size_t>(i + radius)] = w;
        sum += w;
    }
    const float invSum = 1.0f / std::max(1e-6f, sum);
    for (float& w : kernel) {
        w *= invSum;
    }
    return kernel;
}

void separableGaussianBlurAlpha8(
    std::vector<std::uint8_t>& buffer,
    int width,
    int height,
    int featherRadiusPx)
{
    if (featherRadiusPx <= 0 || width <= 0 || height <= 0) {
        return;
    }

    const float sigma = std::max(0.5f, static_cast<float>(featherRadiusPx));
    const int radius = std::clamp(static_cast<int>(std::ceil(sigma * 2.5f)), 1, 150);
    const std::vector<float> kernel = makeGaussianKernel(radius, sigma);

    std::vector<float> temp(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0.0f);

    // 水平卷积
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* srcRow = buffer.data() + static_cast<std::size_t>(y) * width;
        float* dstRow = temp.data() + static_cast<std::size_t>(y) * width;
        for (int x = 0; x < width; ++x) {
            float acc = 0.0f;
            for (int k = -radius; k <= radius; ++k) {
                const int sx = std::clamp(x + k, 0, width - 1);
                acc += static_cast<float>(srcRow[sx]) * kernel[static_cast<std::size_t>(k + radius)];
            }
            dstRow[x] = acc;
        }
    }

    // 垂直卷积
    for (int y = 0; y < height; ++y) {
        std::uint8_t* dstRow = buffer.data() + static_cast<std::size_t>(y) * width;
        for (int x = 0; x < width; ++x) {
            float acc = 0.0f;
            for (int k = -radius; k <= radius; ++k) {
                const int sy = std::clamp(y + k, 0, height - 1);
                acc += temp[static_cast<std::size_t>(sy) * width + x]
                    * kernel[static_cast<std::size_t>(k + radius)];
            }
            dstRow[x] = static_cast<std::uint8_t>(std::clamp(std::lround(acc), 0L, 255L));
        }
    }
}

QRect computeTightNonZeroBounds(const std::vector<std::uint8_t>& alpha, const QRect& bufRect)
{
    int minX = bufRect.width();
    int minY = bufRect.height();
    int maxX = -1;
    int maxY = -1;

    for (int y = 0; y < bufRect.height(); ++y) {
        const std::uint8_t* row = alpha.data() + static_cast<std::size_t>(y) * bufRect.width();
        for (int x = 0; x < bufRect.width(); ++x) {
            if (row[x] > 0) {
                if (x < minX) minX = x;
                if (x > maxX) maxX = x;
                if (y < minY) minY = y;
                if (y > maxY) maxY = y;
            }
        }
    }

    if (maxX < minX || maxY < minY) {
        return {};
    }
    return QRect(bufRect.left() + minX, bufRect.top() + minY, maxX - minX + 1, maxY - minY + 1);
}

// 扫描线奇偶规则栅格化：支持 4x4 超采样抗锯齿
void rasterizePolygonScanline(
    const std::vector<QPointF>& polygon,
    const QRect& region,
    bool antiAlias,
    std::vector<std::uint8_t>& outAlpha)
{
    const int w = region.width();
    const int h = region.height();
    outAlpha.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
    if (polygon.size() < 3 || w <= 0 || h <= 0) {
        return;
    }

    const int subSamples = antiAlias ? 4 : 1;
    const double invSub = 1.0 / static_cast<double>(subSamples);

    std::vector<double> intersections;
    intersections.reserve(32);
    std::vector<std::uint8_t> rowCoverage(static_cast<std::size_t>(w), 0);

    const std::size_t n = polygon.size();

    for (int ry = 0; ry < h; ++ry) {
        std::fill(rowCoverage.begin(), rowCoverage.end(), static_cast<std::uint8_t>(0));
        const double baseY = static_cast<double>(region.top() + ry);

        for (int sy = 0; sy < subSamples; ++sy) {
            const double scanY = baseY + (static_cast<double>(sy) + 0.5) * invSub;
            intersections.clear();

            for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
                const QPointF& p0 = polygon[j];
                const QPointF& p1 = polygon[i];
                const double y0 = p0.y();
                const double y1 = p1.y();
                if ((y0 <= scanY && y1 > scanY) || (y1 <= scanY && y0 > scanY)) {
                    const double t = (scanY - y0) / (y1 - y0);
                    intersections.push_back(p0.x() + t * (p1.x() - p0.x()));
                }
            }

            if (intersections.size() < 2) {
                continue;
            }
            std::sort(intersections.begin(), intersections.end());

            for (std::size_t k = 0; k + 1 < intersections.size(); k += 2) {
                const double xStart = intersections[k] - region.left();
                const double xEnd = intersections[k + 1] - region.left();
                if (xEnd <= 0.0 || xStart >= static_cast<double>(w)) {
                    continue;
                }

                if (!antiAlias) {
                    const int ix0 = std::clamp(static_cast<int>(std::ceil(xStart - 0.5)), 0, w - 1);
                    const int ix1 = std::clamp(static_cast<int>(std::floor(xEnd - 0.5)), -1, w - 1);
                    for (int ix = ix0; ix <= ix1; ++ix) {
                        rowCoverage[static_cast<std::size_t>(ix)] = 1;
                    }
                } else {
                    const int ix0 = std::clamp(static_cast<int>(std::floor(xStart)), 0, w - 1);
                    const int ix1 = std::clamp(static_cast<int>(std::ceil(xEnd)), 0, w - 1);
                    for (int ix = ix0; ix <= ix1; ++ix) {
                        std::uint8_t hits = 0;
                        for (int sx = 0; sx < 4; ++sx) {
                            const double sampleX = static_cast<double>(ix) + (static_cast<double>(sx) + 0.5) * 0.25;
                            if (sampleX >= xStart && sampleX < xEnd) {
                                ++hits;
                            }
                        }
                        rowCoverage[static_cast<std::size_t>(ix)] =
                            static_cast<std::uint8_t>(rowCoverage[static_cast<std::size_t>(ix)] + hits);
                    }
                }
            }
        }

        std::uint8_t* dstRow = outAlpha.data() + static_cast<std::size_t>(ry) * w;
        if (!antiAlias) {
            for (int x = 0; x < w; ++x) {
                dstRow[x] = rowCoverage[static_cast<std::size_t>(x)] ? 255 : 0;
            }
        } else {
            for (int x = 0; x < w; ++x) {
                const std::uint32_t cov = rowCoverage[static_cast<std::size_t>(x)];
                dstRow[x] = static_cast<std::uint8_t>((cov * 255U + 8U) / 16U);
            }
        }
    }
}

std::shared_ptr<core::Tile> makeFullAlphaTile()
{
    auto tile = std::make_shared<core::Tile>(core::PixelFormat::Alpha8, false);
    std::memset(tile->data(), 255, tile->byteSize());
    return tile;
}

} // namespace

SelectionMaskResult buildPolygonSelectionMask(
    const core::PaintDevice* existingMask,
    const QRect& existingBounds,
    const std::vector<QPointF>& polygon,
    const QSize& canvasSize,
    SelectionCombineMode mode,
    bool antiAlias,
    int featherRadiusPx)
{
    SelectionMaskResult result;
    result.maskDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);

    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return result;
    }

    const QRect canvasRect(QPoint(0, 0), canvasSize);
    const bool hasExisting = existingMask && existingMask->allocatedTileCount() > 0 && existingBounds.isValid();

    if (polygon.size() < 3) {
        if (mode != SelectionCombineMode::Replace && hasExisting) {
            result.maskDevice = existingMask->cloneShallow();
            result.bounds = existingBounds.intersected(canvasRect);
        }
        return result;
    }

    double minX = polygon[0].x();
    double maxX = polygon[0].x();
    double minY = polygon[0].y();
    double maxY = polygon[0].y();
    for (const QPointF& pt : polygon) {
        minX = std::min(minX, pt.x());
        maxX = std::max(maxX, pt.x());
        minY = std::min(minY, pt.y());
        maxY = std::max(maxY, pt.y());
    }

    const int pad = (featherRadiusPx > 0) ? (static_cast<int>(std::ceil(featherRadiusPx * 2.5)) + 2) : 2;
    const QRect polyRect = QRect(
        QPoint(static_cast<int>(std::floor(minX)) - pad, static_cast<int>(std::floor(minY)) - pad),
        QPoint(static_cast<int>(std::ceil(maxX)) + pad, static_cast<int>(std::ceil(maxY)) + pad))
                               .intersected(canvasRect);

    if (polyRect.isEmpty()) {
        if ((mode == SelectionCombineMode::Add || mode == SelectionCombineMode::Subtract) && hasExisting) {
            result.maskDevice = existingMask->cloneShallow();
            result.bounds = existingBounds.intersected(canvasRect);
        }
        return result;
    }

    std::vector<std::uint8_t> polyAlpha;
    rasterizePolygonScanline(polygon, polyRect, antiAlias, polyAlpha);
    if (featherRadiusPx > 0) {
        separableGaussianBlurAlpha8(polyAlpha, polyRect.width(), polyRect.height(), featherRadiusPx);
    }

    if (mode == SelectionCombineMode::Replace || !hasExisting) {
        if (mode == SelectionCombineMode::Subtract || mode == SelectionCombineMode::Intersect) {
            return result; // 空选区减去/交叉仍为空
        }
        const QRect tight = computeTightNonZeroBounds(polyAlpha, polyRect);
        if (!tight.isEmpty()) {
            const std::uint8_t* ptr = polyAlpha.data()
                + static_cast<std::size_t>(tight.top() - polyRect.top()) * polyRect.width()
                + static_cast<std::size_t>(tight.left() - polyRect.left());
            result.maskDevice->writeRect(tight, ptr, polyRect.width());
            result.bounds = tight;
        }
        return result;
    }

    if (mode == SelectionCombineMode::Add) {
        result.maskDevice = existingMask->cloneShallow();
        std::vector<std::uint8_t> existingBuf(static_cast<std::size_t>(polyRect.width()) * polyRect.height(), 0);
        existingMask->readRect(polyRect, existingBuf.data(), polyRect.width());
        for (std::size_t i = 0; i < polyAlpha.size(); ++i) {
            existingBuf[i] = std::max(existingBuf[i], polyAlpha[i]);
        }
        result.maskDevice->writeRect(polyRect, existingBuf.data(), polyRect.width());
        const QRect addedTight = computeTightNonZeroBounds(polyAlpha, polyRect);
        result.bounds = addedTight.isEmpty() ? existingBounds : existingBounds.united(addedTight);
        return result;
    }

    if (mode == SelectionCombineMode::Subtract) {
        result.maskDevice = existingMask->cloneShallow();
        const QRect inter = polyRect.intersected(existingBounds);
        if (inter.isEmpty()) {
            result.bounds = existingBounds;
            return result;
        }
        std::vector<std::uint8_t> existingBuf(static_cast<std::size_t>(inter.width()) * inter.height(), 0);
        existingMask->readRect(inter, existingBuf.data(), inter.width());
        for (int y = 0; y < inter.height(); ++y) {
            const std::uint8_t* subRow = polyAlpha.data()
                + static_cast<std::size_t>(inter.top() - polyRect.top() + y) * polyRect.width()
                + static_cast<std::size_t>(inter.left() - polyRect.left());
            std::uint8_t* dstRow = existingBuf.data() + static_cast<std::size_t>(y) * inter.width();
            for (int x = 0; x < inter.width(); ++x) {
                const std::uint32_t invSub = 255U - subRow[x];
                dstRow[x] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(dstRow[x]) * invSub + 127U) / 255U);
            }
        }
        result.maskDevice->writeRect(inter, existingBuf.data(), inter.width());
        result.bounds = existingBounds;
        return result;
    }

    // SelectionCombineMode::Intersect
    const QRect inter = polyRect.intersected(existingBounds);
    if (inter.isEmpty()) {
        return result;
    }
    std::vector<std::uint8_t> existingBuf(static_cast<std::size_t>(inter.width()) * inter.height(), 0);
    existingMask->readRect(inter, existingBuf.data(), inter.width());
    for (int y = 0; y < inter.height(); ++y) {
        const std::uint8_t* polyRow = polyAlpha.data()
            + static_cast<std::size_t>(inter.top() - polyRect.top() + y) * polyRect.width()
            + static_cast<std::size_t>(inter.left() - polyRect.left());
        std::uint8_t* dstRow = existingBuf.data() + static_cast<std::size_t>(y) * inter.width();
        for (int x = 0; x < inter.width(); ++x) {
            dstRow[x] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(dstRow[x]) * polyRow[x] + 127U) / 255U);
        }
    }
    const QRect tight = computeTightNonZeroBounds(existingBuf, inter);
    if (!tight.isEmpty()) {
        const std::uint8_t* ptr = existingBuf.data()
            + static_cast<std::size_t>(tight.top() - inter.top()) * inter.width()
            + static_cast<std::size_t>(tight.left() - inter.left());
        result.maskDevice->writeRect(tight, ptr, inter.width());
        result.bounds = tight;
    }
    return result;
}

SelectionMaskResult buildFullSelectionMask(const QSize& canvasSize)
{
    SelectionMaskResult result;
    result.maskDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return result;
    }

    auto fullTile = makeFullAlphaTile();
    const int tilesX = (canvasSize.width() + core::kTileSize - 1) / core::kTileSize;
    const int tilesY = (canvasSize.height() + core::kTileSize - 1) / core::kTileSize;
    result.maskDevice->reserveTiles(static_cast<std::size_t>(tilesX) * static_cast<std::size_t>(tilesY));

    for (int ty = 0; ty < tilesY; ++ty) {
        const int remH = std::min(core::kTileSize, canvasSize.height() - ty * core::kTileSize);
        for (int tx = 0; tx < tilesX; ++tx) {
            const int remW = std::min(core::kTileSize, canvasSize.width() - tx * core::kTileSize);
            if (remW == core::kTileSize && remH == core::kTileSize) {
                result.maskDevice->setTile({tx, ty}, fullTile);
            } else {
                auto edgeTile = std::make_shared<core::Tile>(core::PixelFormat::Alpha8, true);
                for (int r = 0; r < remH; ++r) {
                    std::memset(edgeTile->data() + static_cast<std::size_t>(r) * core::kTileSize, 255, static_cast<std::size_t>(remW));
                }
                result.maskDevice->setTile({tx, ty}, std::move(edgeTile));
            }
        }
    }
    result.bounds = QRect(QPoint(0, 0), canvasSize);
    return result;
}

SelectionMaskResult invertSelectionMask(const core::PaintDevice* existingMask, const QSize& canvasSize)
{
    if (!existingMask || existingMask->allocatedTileCount() == 0) {
        return buildFullSelectionMask(canvasSize);
    }

    SelectionMaskResult result;
    result.maskDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return result;
    }

    auto fullTile = makeFullAlphaTile();
    const int tilesX = (canvasSize.width() + core::kTileSize - 1) / core::kTileSize;
    const int tilesY = (canvasSize.height() + core::kTileSize - 1) / core::kTileSize;
    result.maskDevice->reserveTiles(static_cast<std::size_t>(tilesX) * static_cast<std::size_t>(tilesY));

    bool anyNonZero = false;
    for (int ty = 0; ty < tilesY; ++ty) {
        const int remH = std::min(core::kTileSize, canvasSize.height() - ty * core::kTileSize);
        for (int tx = 0; tx < tilesX; ++tx) {
            const int remW = std::min(core::kTileSize, canvasSize.width() - tx * core::kTileSize);
            auto srcTile = existingMask->tileForRead({tx, ty});
            if (!srcTile) {
                anyNonZero = true;
                if (remW == core::kTileSize && remH == core::kTileSize) {
                    result.maskDevice->setTile({tx, ty}, fullTile);
                } else {
                    auto edgeTile = std::make_shared<core::Tile>(core::PixelFormat::Alpha8, true);
                    for (int r = 0; r < remH; ++r) {
                        std::memset(edgeTile->data() + static_cast<std::size_t>(r) * core::kTileSize, 255, static_cast<std::size_t>(remW));
                    }
                    result.maskDevice->setTile({tx, ty}, std::move(edgeTile));
                }
            } else {
                auto invTile = std::make_shared<core::Tile>(core::PixelFormat::Alpha8, true);
                bool tileHasNonZero = false;
                for (int r = 0; r < remH; ++r) {
                    const std::uint8_t* sRow = srcTile->data() + static_cast<std::size_t>(r) * core::kTileSize;
                    std::uint8_t* dRow = invTile->data() + static_cast<std::size_t>(r) * core::kTileSize;
                    for (int c = 0; c < remW; ++c) {
                        const std::uint8_t v = static_cast<std::uint8_t>(255U - sRow[c]);
                        dRow[c] = v;
                        if (v > 0) {
                            tileHasNonZero = true;
                        }
                    }
                }
                if (tileHasNonZero) {
                    anyNonZero = true;
                    result.maskDevice->setTile({tx, ty}, std::move(invTile));
                }
            }
        }
    }

    if (anyNonZero) {
        result.bounds = QRect(QPoint(0, 0), canvasSize);
    }
    return result;
}

SelectionMaskResult featherSelectionMask(
    const core::PaintDevice* existingMask,
    const QRect& existingBounds,
    const QSize& canvasSize,
    int featherRadiusPx)
{
    SelectionMaskResult result;
    result.maskDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
    if (!existingMask || existingMask->allocatedTileCount() == 0 || !existingBounds.isValid() || featherRadiusPx <= 0) {
        if (existingMask) {
            result.maskDevice = existingMask->cloneShallow();
            result.bounds = existingBounds;
        }
        return result;
    }

    const int pad = static_cast<int>(std::ceil(featherRadiusPx * 2.5)) + 2;
    const QRect region = existingBounds.adjusted(-pad, -pad, pad, pad)
                             .intersected(QRect(QPoint(0, 0), canvasSize));
    if (region.isEmpty()) {
        return result;
    }

    std::vector<std::uint8_t> buf(static_cast<std::size_t>(region.width()) * region.height(), 0);
    existingMask->readRect(region, buf.data(), region.width());
    separableGaussianBlurAlpha8(buf, region.width(), region.height(), featherRadiusPx);

    const QRect tight = computeTightNonZeroBounds(buf, region);
    if (!tight.isEmpty()) {
        const std::uint8_t* ptr = buf.data()
            + static_cast<std::size_t>(tight.top() - region.top()) * region.width()
            + static_cast<std::size_t>(tight.left() - region.left());
        result.maskDevice->writeRect(tight, ptr, region.width());
        result.bounds = tight;
    }
    return result;
}

QPointF snapToStrongestEdge(
    const std::uint8_t* patchRgba8,
    int patchWidth,
    int patchHeight,
    int patchStrideBytes,
    const QPoint& patchOriginCanvas,
    const QPointF& cursorCanvas,
    int searchRadiusPx,
    double contrastThreshold)
{
    if (!patchRgba8 || patchWidth < 3 || patchHeight < 3 || searchRadiusPx <= 0) {
        return cursorCanvas;
    }

    auto luma = [&](int x, int y) -> double {
        const std::uint8_t* px = patchRgba8 + static_cast<std::ptrdiff_t>(y) * patchStrideBytes + static_cast<std::ptrdiff_t>(x) * 4;
        return 0.299 * px[0] + 0.587 * px[1] + 0.114 * px[2];
    };

    const double localCx = cursorCanvas.x() - patchOriginCanvas.x();
    const double localCy = cursorCanvas.y() - patchOriginCanvas.y();
    const double maxDist = std::max(1.0, static_cast<double>(searchRadiusPx));

    double bestScore = contrastThreshold;
    QPointF bestPoint = cursorCanvas;

    const int x0 = std::max(1, static_cast<int>(std::floor(localCx)) - searchRadiusPx);
    const int x1 = std::min(patchWidth - 2, static_cast<int>(std::ceil(localCx)) + searchRadiusPx);
    const int y0 = std::max(1, static_cast<int>(std::floor(localCy)) - searchRadiusPx);
    const int y1 = std::min(patchHeight - 2, static_cast<int>(std::ceil(localCy)) + searchRadiusPx);

    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const double dist = std::hypot(static_cast<double>(x) - localCx, static_cast<double>(y) - localCy);
            if (dist > maxDist) {
                continue;
            }
            // 3x3 Sobel 梯度幅值
            const double gx = -luma(x - 1, y - 1) - 2.0 * luma(x - 1, y) - luma(x - 1, y + 1)
                + luma(x + 1, y - 1) + 2.0 * luma(x + 1, y) + luma(x + 1, y + 1);
            const double gy = -luma(x - 1, y - 1) - 2.0 * luma(x, y - 1) - luma(x + 1, y - 1)
                + luma(x - 1, y + 1) + 2.0 * luma(x, y + 1) + luma(x + 1, y + 1);
            const double grad = std::hypot(gx, gy) * 0.25;

            // 距离中心越近权重越高，防止跳变到远处无关强边
            const double distWeight = 1.0 - 0.35 * (dist / maxDist);
            const double score = grad * distWeight;
            if (score > bestScore) {
                bestScore = score;
                bestPoint = QPointF(patchOriginCanvas.x() + x + 0.5, patchOriginCanvas.y() + y + 0.5);
            }
        }
    }

    return bestPoint;
}

} // namespace yh::algo
