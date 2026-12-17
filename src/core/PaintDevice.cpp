#include "core/PaintDevice.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace yh::core {

namespace {

int floorDiv(int a, int b) noexcept
{
    int q = a / b;
    int r = a % b;
    if ((r != 0) && ((r < 0) != (b < 0))) {
        --q;
    }
    return q;
}

// 64-bit 宽字扫描，遇到首个非零字节立即早退（不透明图像 1 ns 返回 false）
bool isBlockAllZero(const std::uint8_t* src, int rows, int rowBytes, int srcStride) noexcept
{
    for (int y = 0; y < rows; ++y) {
        const std::uint8_t* line = src + static_cast<std::ptrdiff_t>(y) * srcStride;
        int x = 0;
        for (; x + 8 <= rowBytes; x += 8) {
            std::uint64_t word = 0;
            std::memcpy(&word, line + x, 8);
            if (word != 0) {
                return false;
            }
        }
        for (; x < rowBytes; ++x) {
            if (line[x] != 0) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

PaintDevice::PaintDevice(PixelFormat format)
    : m_format(format)
{
}

void PaintDevice::reserveTiles(std::size_t tileCount)
{
    m_tiles.reserve(tileCount);
}

std::shared_ptr<const Tile> PaintDevice::tileForRead(TileCoord coord) const
{
    const auto it = m_tiles.find(coord);
    if (it == m_tiles.end()) {
        return nullptr;
    }
    return it->second;
}

std::shared_ptr<Tile> PaintDevice::tileForWrite(TileCoord coord, bool zeroInitNew)
{
    auto it = m_tiles.find(coord);
    if (it == m_tiles.end()) {
        auto tile = std::make_shared<Tile>(m_format, zeroInitNew);
        m_tiles.emplace(coord, tile);
        return tile;
    }
    if (it->second.use_count() > 1) {
        it->second = it->second->clone();
    } else {
        it->second->bumpContentId();
    }
    return it->second;
}

void PaintDevice::setTile(TileCoord coord, std::shared_ptr<Tile> tile)
{
    if (!tile) {
        m_tiles.erase(coord);
        return;
    }
    m_tiles[coord] = std::move(tile);
}

std::shared_ptr<PaintDevice> PaintDevice::cloneShallow() const
{
    auto copy = std::make_shared<PaintDevice>(m_format);
    copy->m_tiles = m_tiles;
    return copy;
}

void PaintDevice::writeRect(const QRect& rect, const std::uint8_t* srcData, int srcStrideBytes)
{
    if (!rect.isValid() || rect.isEmpty() || !srcData || srcStrideBytes <= 0) {
        return;
    }

    const std::size_t bpp = bytesPerPixel(m_format);
    const TileCoord startTile = pixelToTile(rect.left(), rect.top());
    const TileCoord endTile = pixelToTile(rect.right(), rect.bottom());

    const std::size_t spanTiles = static_cast<std::size_t>(endTile.x - startTile.x + 1)
        * static_cast<std::size_t>(endTile.y - startTile.y + 1);
    if (m_tiles.empty() && spanTiles > 64) {
        m_tiles.reserve(spanTiles);
    }

    for (int ty = startTile.y; ty <= endTile.y; ++ty) {
        for (int tx = startTile.x; tx <= endTile.x; ++tx) {
            const QRect tileRect(tx * kTileSize, ty * kTileSize, kTileSize, kTileSize);
            const QRect inter = rect.intersected(tileRect);
            if (inter.isEmpty()) {
                continue;
            }

            const int srcOffsetX = inter.left() - rect.left();
            const int srcOffsetY = inter.top() - rect.top();
            const std::uint8_t* srcStart = srcData
                + static_cast<std::ptrdiff_t>(srcOffsetY) * srcStrideBytes
                + static_cast<std::ptrdiff_t>(srcOffsetX) * static_cast<std::ptrdiff_t>(bpp);
            const int copyRowBytes = inter.width() * static_cast<int>(bpp);

            const TileCoord coord{tx, ty};
            const bool isNewTile = (m_tiles.find(coord) == m_tiles.end());
            if (isNewTile && isBlockAllZero(srcStart, inter.height(), copyRowBytes, srcStrideBytes)) {
                continue;
            }

            const bool coversFullTile = (inter.width() == kTileSize && inter.height() == kTileSize);
            auto tile = tileForWrite(coord, !coversFullTile);
            const std::size_t tileStride = tile->bytesPerRow();
            const int dstOffsetX = inter.left() - tileRect.left();
            const int dstOffsetY = inter.top() - tileRect.top();
            std::uint8_t* dstStart = tile->data()
                + static_cast<std::ptrdiff_t>(dstOffsetY) * static_cast<std::ptrdiff_t>(tileStride)
                + static_cast<std::ptrdiff_t>(dstOffsetX) * static_cast<std::ptrdiff_t>(bpp);

            for (int row = 0; row < inter.height(); ++row) {
                std::memcpy(
                    dstStart + static_cast<std::ptrdiff_t>(row) * static_cast<std::ptrdiff_t>(tileStride),
                    srcStart + static_cast<std::ptrdiff_t>(row) * srcStrideBytes,
                    static_cast<std::size_t>(copyRowBytes));
            }
            tile->recomputeOpacityFlag();
        }
    }
}

void PaintDevice::readRect(const QRect& rect, std::uint8_t* dstData, int dstStrideBytes) const
{
    if (!rect.isValid() || rect.isEmpty() || !dstData || dstStrideBytes <= 0) {
        return;
    }

    const std::size_t bpp = bytesPerPixel(m_format);
    const std::size_t fullRowBytes = static_cast<std::size_t>(rect.width()) * bpp;

    for (int row = 0; row < rect.height(); ++row) {
        std::memset(dstData + static_cast<std::ptrdiff_t>(row) * dstStrideBytes, 0, fullRowBytes);
    }

    if (m_tiles.empty()) {
        return;
    }

    const TileCoord startTile = pixelToTile(rect.left(), rect.top());
    const TileCoord endTile = pixelToTile(rect.right(), rect.bottom());

    for (int ty = startTile.y; ty <= endTile.y; ++ty) {
        for (int tx = startTile.x; tx <= endTile.x; ++tx) {
            auto tile = tileForRead(TileCoord{tx, ty});
            if (!tile) {
                continue;
            }

            const QRect tileRect(tx * kTileSize, ty * kTileSize, kTileSize, kTileSize);
            const QRect inter = rect.intersected(tileRect);
            if (inter.isEmpty()) {
                continue;
            }

            const std::size_t tileStride = tile->bytesPerRow();
            const int srcOffsetX = inter.left() - tileRect.left();
            const int srcOffsetY = inter.top() - tileRect.top();
            const std::uint8_t* srcStart = tile->data()
                + static_cast<std::ptrdiff_t>(srcOffsetY) * static_cast<std::ptrdiff_t>(tileStride)
                + static_cast<std::ptrdiff_t>(srcOffsetX) * static_cast<std::ptrdiff_t>(bpp);

            const int dstOffsetX = inter.left() - rect.left();
            const int dstOffsetY = inter.top() - rect.top();
            std::uint8_t* dstStart = dstData
                + static_cast<std::ptrdiff_t>(dstOffsetY) * dstStrideBytes
                + static_cast<std::ptrdiff_t>(dstOffsetX) * static_cast<std::ptrdiff_t>(bpp);

            const std::size_t copyRowBytes = static_cast<std::size_t>(inter.width()) * bpp;
            for (int row = 0; row < inter.height(); ++row) {
                std::memcpy(
                    dstStart + static_cast<std::ptrdiff_t>(row) * dstStrideBytes,
                    srcStart + static_cast<std::ptrdiff_t>(row) * static_cast<std::ptrdiff_t>(tileStride),
                    copyRowBytes);
            }
        }
    }
}

void PaintDevice::copyFromPixels(int width, int height, const std::uint8_t* srcData, int srcStrideBytes)
{
    clear();
    if (width <= 0 || height <= 0 || !srcData) {
        return;
    }
    writeRect(QRect(0, 0, width, height), srcData, srcStrideBytes);
}

void PaintDevice::renderThumbnailRgba8(
    const QRect& canvasRect,
    int thumbWidth,
    int thumbHeight,
    std::uint8_t* dstRgba8,
    int dstStrideBytes) const
{
    if (!canvasRect.isValid() || canvasRect.isEmpty() || thumbWidth <= 0 || thumbHeight <= 0 || !dstRgba8) {
        return;
    }

    for (int y = 0; y < thumbHeight; ++y) {
        std::memset(dstRgba8 + static_cast<std::ptrdiff_t>(y) * dstStrideBytes, 0, static_cast<std::size_t>(thumbWidth) * 4);
    }

    if (m_tiles.empty() || m_format != PixelFormat::Rgba8Premul) {
        return;
    }

    const double scaleX = static_cast<double>(canvasRect.width()) / static_cast<double>(thumbWidth);
    const double scaleY = static_cast<double>(canvasRect.height()) / static_cast<double>(thumbHeight);

    for (int ty = 0; ty < thumbHeight; ++ty) {
        const int py = std::clamp(
            canvasRect.top() + static_cast<int>((static_cast<double>(ty) + 0.5) * scaleY),
            canvasRect.top(),
            canvasRect.bottom());
        const int tileY = floorDiv(py, kTileSize);
        const int localY = py - tileY * kTileSize;

        std::uint8_t* dstRow = dstRgba8 + static_cast<std::ptrdiff_t>(ty) * dstStrideBytes;

        int cachedTileX = std::numeric_limits<int>::min();
        std::shared_ptr<const Tile> cachedTile;

        for (int tx = 0; tx < thumbWidth; ++tx) {
            const int px = std::clamp(
                canvasRect.left() + static_cast<int>((static_cast<double>(tx) + 0.5) * scaleX),
                canvasRect.left(),
                canvasRect.right());
            const int tileX = floorDiv(px, kTileSize);
            if (tileX != cachedTileX) {
                cachedTileX = tileX;
                cachedTile = tileForRead(TileCoord{tileX, tileY});
            }
            if (!cachedTile) {
                continue;
            }
            const int localX = px - tileX * kTileSize;
            const std::uint8_t* srcPx = cachedTile->data()
                + (static_cast<std::ptrdiff_t>(localY) * kTileSize + localX) * 4;
            std::memcpy(dstRow + static_cast<std::ptrdiff_t>(tx) * 4, srcPx, 4);
        }
    }
}

QRect PaintDevice::exactBounds() const
{
    if (m_tiles.empty()) {
        return {};
    }

    int minTx = std::numeric_limits<int>::max();
    int minTy = std::numeric_limits<int>::max();
    int maxTx = std::numeric_limits<int>::min();
    int maxTy = std::numeric_limits<int>::min();

    for (const auto& [coord, tile] : m_tiles) {
        if (!tile) {
            continue;
        }
        minTx = std::min(minTx, coord.x);
        minTy = std::min(minTy, coord.y);
        maxTx = std::max(maxTx, coord.x);
        maxTy = std::max(maxTy, coord.y);
    }

    if (minTx > maxTx) {
        return {};
    }

    return QRect(
        minTx * kTileSize,
        minTy * kTileSize,
        (maxTx - minTx + 1) * kTileSize,
        (maxTy - minTy + 1) * kTileSize);
}

void PaintDevice::clear()
{
    m_tiles.clear();
}

TileCoord PaintDevice::pixelToTile(int px, int py) noexcept
{
    return TileCoord{floorDiv(px, kTileSize), floorDiv(py, kTileSize)};
}

} // namespace yh::core
