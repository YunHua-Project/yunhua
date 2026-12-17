#include "core/TiledPyramid.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <thread>

namespace yh::core {

namespace {

// 从上一级 4 个子分块 (2*tx + dx, 2*ty + dy) 2x2 盒式滤波生成当前级 1 个 64x64 分块
std::shared_ptr<Tile> downsample2x2FromFourTiles(
    const PaintDevice& prevDevice,
    TileCoord dstCoord)
{
    const std::shared_ptr<const Tile> srcTiles[2][2] = {
        {
            prevDevice.tileForRead(TileCoord{dstCoord.x * 2 + 0, dstCoord.y * 2 + 0}),
            prevDevice.tileForRead(TileCoord{dstCoord.x * 2 + 1, dstCoord.y * 2 + 0}),
        },
        {
            prevDevice.tileForRead(TileCoord{dstCoord.x * 2 + 0, dstCoord.y * 2 + 1}),
            prevDevice.tileForRead(TileCoord{dstCoord.x * 2 + 1, dstCoord.y * 2 + 1}),
        }
    };

    if (!srcTiles[0][0] && !srcTiles[0][1] && !srcTiles[1][0] && !srcTiles[1][1]) {
        return nullptr;
    }

    auto dstTile = std::make_shared<Tile>(PixelFormat::Rgba8Premul, false);
    std::uint8_t* dstData = dstTile->data();
    constexpr int half = kTileSize / 2; // 32
    constexpr int tileRowStride = kTileSize * 4;

    bool allOpaque = true;

    for (int qy = 0; qy < 2; ++qy) {
        for (int qx = 0; qx < 2; ++qx) {
            const auto& srcTile = srcTiles[qy][qx];
            const int dstBaseX = qx * half;
            const int dstBaseY = qy * half;

            if (!srcTile) {
                allOpaque = false;
                for (int y = 0; y < half; ++y) {
                    std::memset(
                        dstData + static_cast<std::ptrdiff_t>(dstBaseY + y) * tileRowStride + dstBaseX * 4,
                        0,
                        static_cast<std::size_t>(half) * 4U);
                }
                continue;
            }

            const std::uint8_t* srcData = srcTile->data();
            if (!srcTile->isFullyOpaque()) {
                allOpaque = false;
            }

            for (int y = 0; y < half; ++y) {
                const std::uint8_t* row0 = srcData + static_cast<std::ptrdiff_t>(y * 2) * tileRowStride;
                const std::uint8_t* row1 = row0 + tileRowStride;
                std::uint8_t* dstRow = dstData
                    + static_cast<std::ptrdiff_t>(dstBaseY + y) * tileRowStride
                    + dstBaseX * 4;

                for (int x = 0; x < half; ++x) {
                    const std::uint8_t* p00 = row0 + x * 8;
                    const std::uint8_t* p10 = p00 + 4;
                    const std::uint8_t* p01 = row1 + x * 8;
                    const std::uint8_t* p11 = p01 + 4;

                    std::uint8_t* out = dstRow + x * 4;
                    out[0] = static_cast<std::uint8_t>((p00[0] + p10[0] + p01[0] + p11[0] + 2) >> 2);
                    out[1] = static_cast<std::uint8_t>((p00[1] + p10[1] + p01[1] + p11[1] + 2) >> 2);
                    out[2] = static_cast<std::uint8_t>((p00[2] + p10[2] + p01[2] + p11[2] + 2) >> 2);
                    out[3] = static_cast<std::uint8_t>((p00[3] + p10[3] + p01[3] + p11[3] + 2) >> 2);
                }
            }
        }
    }

    dstTile->setFullyOpaque(allOpaque);
    return dstTile;
}

} // namespace

TiledPyramid::TiledPyramid(std::shared_ptr<PaintDevice> level0)
{
    if (!level0) {
        level0 = std::make_shared<PaintDevice>(PixelFormat::Rgba8Premul);
    }
    m_levels.push_back(std::move(level0));
    m_levelSizes.push_back(QSize());
}

std::shared_ptr<PaintDevice> TiledPyramid::baseDeviceForWrite()
{
    if (m_levels[0].use_count() > 1) {
        m_levels[0] = m_levels[0]->cloneShallow();
    }
    return m_levels[0];
}

std::shared_ptr<const PaintDevice> TiledPyramid::deviceAtLevel(std::size_t level) const
{
    if (m_levels.empty()) {
        return nullptr;
    }
    const std::size_t idx = std::min(level, m_levels.size() - 1);
    return m_levels[idx];
}

QSize TiledPyramid::sizeAtLevel(std::size_t level) const noexcept
{
    if (m_levelSizes.empty()) {
        return {};
    }
    const std::size_t idx = std::min(level, m_levelSizes.size() - 1);
    return m_levelSizes[idx];
}

double TiledPyramid::scaleAtLevel(std::size_t level) const noexcept
{
    if (level == 0) {
        return 1.0;
    }
    return 1.0 / static_cast<double>(1ULL << std::min<std::size_t>(level, 16));
}

std::size_t TiledPyramid::levelForScale(double displayScale) const noexcept
{
    if (m_levels.size() <= 1 || displayScale >= 0.85) {
        return 0;
    }

    std::size_t best = 0;
    for (std::size_t i = 1; i < m_levels.size(); ++i) {
        if (scaleAtLevel(i) >= displayScale * 0.85) {
            best = i;
        } else {
            break;
        }
    }
    return best;
}

void TiledPyramid::ensureLevelSizes(const QSize& baseSize)
{
    if (baseSize == m_baseSize && m_levels.size() == m_levelSizes.size() && !m_levels.empty()) {
        return;
    }

    m_baseSize = baseSize;
    auto base = m_levels.front();
    m_levels.clear();
    m_levelSizes.clear();
    m_levels.push_back(base);
    m_levelSizes.push_back(baseSize);

    if (!baseSize.isValid() || baseSize.isEmpty()) {
        return;
    }

    int w = baseSize.width();
    int h = baseSize.height();
    while (w > 32 || h > 32) {
        w = std::max(1, (w + 1) / 2);
        h = std::max(1, (h + 1) / 2);
        m_levels.push_back(std::make_shared<PaintDevice>(base->format()));
        m_levelSizes.push_back(QSize(w, h));
    }
}

void TiledPyramid::rebuildAll(const QSize& baseSize)
{
    if (!baseSize.isValid() || baseSize.isEmpty()) {
        return;
    }
    ensureLevelSizes(baseSize);
    if (m_levels[0]->allocatedTileCount() == 0) {
        for (std::size_t i = 1; i < m_levels.size(); ++i) {
            m_levels[i]->clear();
        }
        return;
    }
    updateDirtyRect(baseSize, QRect(QPoint(0, 0), baseSize));
}

void TiledPyramid::updateDirtyRect(const QSize& baseSize, const QRect& dirtyLevel0Rect)
{
    if (!baseSize.isValid() || baseSize.isEmpty() || !dirtyLevel0Rect.isValid() || dirtyLevel0Rect.isEmpty()) {
        return;
    }

    ensureLevelSizes(baseSize);
    if (m_levels.size() <= 1) {
        return;
    }

    QRect currentRect = dirtyLevel0Rect.intersected(QRect(QPoint(0, 0), baseSize));
    if (currentRect.isEmpty()) {
        return;
    }

    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());

    for (std::size_t lvl = 1; lvl < m_levels.size(); ++lvl) {
        const QSize dstSize = m_levelSizes[lvl];
        const int x0 = currentRect.left() / 2;
        const int y0 = currentRect.top() / 2;
        const int x1 = std::min(dstSize.width() - 1, currentRect.right() / 2);
        const int y1 = std::min(dstSize.height() - 1, currentRect.bottom() / 2);
        currentRect = QRect(QPoint(x0, y0), QPoint(x1, y1));

        const TileCoord tStart = PaintDevice::pixelToTile(x0, y0);
        const TileCoord tEnd = PaintDevice::pixelToTile(x1, y1);

        std::vector<TileCoord> coords;
        coords.reserve(static_cast<std::size_t>((tEnd.x - tStart.x + 1) * (tEnd.y - tStart.y + 1)));
        for (int ty = tStart.y; ty <= tEnd.y; ++ty) {
            for (int tx = tStart.x; tx <= tEnd.x; ++tx) {
                coords.push_back(TileCoord{tx, ty});
            }
        }

        const PaintDevice& prevDev = *m_levels[lvl - 1];
        // 若该金字塔层级被其他复制图层 COW 共享，先分离哈希表（未改动的分块仍共享）
        if (m_levels[lvl].use_count() > 1) {
            m_levels[lvl] = m_levels[lvl]->cloneShallow();
        }
        PaintDevice& dstDev = *m_levels[lvl];
        dstDev.reserveTiles(coords.size());

        std::vector<std::shared_ptr<Tile>> produced(coords.size());
        auto computeChunk = [&](std::size_t beginIdx, std::size_t endIdx) {
            for (std::size_t i = beginIdx; i < endIdx; ++i) {
                produced[i] = downsample2x2FromFourTiles(prevDev, coords[i]);
            }
        };

        if (coords.size() >= 32 && hwThreads > 1) {
            const std::size_t workerCount = std::min<std::size_t>(hwThreads, coords.size() / 16);
            std::vector<std::thread> workers;
            workers.reserve(workerCount);
            const std::size_t chunk = (coords.size() + workerCount - 1) / workerCount;
            for (std::size_t w = 0; w < workerCount; ++w) {
                const std::size_t b = w * chunk;
                const std::size_t e = std::min(coords.size(), b + chunk);
                if (b < e) {
                    workers.emplace_back(computeChunk, b, e);
                }
            }
            for (auto& t : workers) {
                t.join();
            }
        } else {
            computeChunk(0, coords.size());
        }

        for (std::size_t i = 0; i < coords.size(); ++i) {
            dstDev.setTile(coords[i], std::move(produced[i]));
        }
    }
}

std::shared_ptr<TiledPyramid> TiledPyramid::cloneShallow() const
{
    // 全层级（含 Level 0）O(1) COW 共享，复制 1GB 图层仅递增 shared_ptr 引用计数，耗时微秒级
    auto copy = std::make_shared<TiledPyramid>(m_levels[0]);
    copy->m_baseSize = m_baseSize;
    copy->m_levelSizes = m_levelSizes;
    copy->m_levels = m_levels;
    return copy;
}

void TiledPyramid::renderFastThumbnailRgba8(
    const QSize& canvasSize,
    int thumbWidth,
    int thumbHeight,
    std::uint8_t* dstRgba8,
    int dstStrideBytes) const
{
    if (m_levels.empty() || m_levels[0]->allocatedTileCount() == 0) {
        if (dstRgba8 && thumbWidth > 0 && thumbHeight > 0) {
            for (int y = 0; y < thumbHeight; ++y) {
                std::memset(dstRgba8 + static_cast<std::ptrdiff_t>(y) * dstStrideBytes, 0, static_cast<std::size_t>(thumbWidth) * 4U);
            }
        }
        return;
    }

    // 优先使用最小金字塔层（<= 256px，仅十余个分块），耗时 < 0.05ms 且自带抗锯齿
    const std::size_t smallestIdx = m_levels.size() - 1;
    const QSize sampleSize = (smallestIdx > 0 && m_levelSizes[smallestIdx].isValid())
        ? m_levelSizes[smallestIdx]
        : canvasSize;

    m_levels[smallestIdx]->renderThumbnailRgba8(
        QRect(QPoint(0, 0), sampleSize),
        thumbWidth,
        thumbHeight,
        dstRgba8,
        dstStrideBytes);
}

} // namespace yh::core
