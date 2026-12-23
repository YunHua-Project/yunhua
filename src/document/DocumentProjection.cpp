#include "document/DocumentProjection.h"

#include "algo/AutoColorOps.h"
#include "algo/BlendOps.h"
#include "algo/ColorGradingOps.h"
#include "core/PaintDevice.h"
#include "core/TiledPyramid.h"
#include "document/Document.h"
#include "document/LayerNode.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <thread>

namespace yh::doc {

namespace {

struct LayerRenderSlice {
    std::shared_ptr<const core::PaintDevice> device;
    QPoint scaledOffset;
    float opacity = 1.0f;
    algo::BlendMode blendMode = algo::BlendMode::Normal;
};

struct GroupRenderNode {
    bool passThrough = true;
    float opacity = 1.0f;
    algo::BlendMode blendMode = algo::BlendMode::Normal;
    std::vector<LayerRenderSlice> layers;
};

std::vector<GroupRenderNode> collectVisibleGroups(
    const Document& doc,
    std::size_t mipLevel,
    double scale,
    const QUuid& excludeLayerId = QUuid())
{
    std::vector<GroupRenderNode> result;
    // m_groups 按 Z 轴从底到顶存储 (0 = 最底层，back = 最顶层)
    for (const auto& group : doc.groups()) {
        if (!group || !group->isVisible() || group->opacity() <= 0.0f) {
            continue;
        }

        GroupRenderNode gNode;
        gNode.passThrough = group->isPassThrough();
        gNode.opacity = group->opacity();
        gNode.blendMode = group->blendMode();
        const QPoint groupOffset = group->offset();

        for (const auto& child : group->children()) {
            if (!child || !child->isVisible() || child->opacity() <= 0.0f) {
                continue;
            }
            if (!excludeLayerId.isNull() && child->id() == excludeLayerId) {
                continue;
            }
            if (child->type() != LayerType::Raster) {
                continue;
            }
            const auto* raster = static_cast<const RasterLayer*>(child.get());
            if (!raster->hasVisualContent()) {
                continue;
            }

            const std::size_t maxAvail = raster->pyramid()->levelCount() > 0
                ? raster->pyramid()->levelCount() - 1
                : 0;
            const std::size_t useLevel = std::min(mipLevel, maxAvail);
            auto dev = raster->pyramid()->deviceAtLevel(useLevel);
            if (!dev || dev->allocatedTileCount() == 0) {
                continue;
            }

            const QPoint rawOff = groupOffset + child->offset();
            const QPoint scaledOff(
                static_cast<int>(std::lround(rawOff.x() * scale)),
                static_cast<int>(std::lround(rawOff.y() * scale)));

            gNode.layers.push_back(LayerRenderSlice{
                std::move(dev),
                scaledOff,
                gNode.passThrough ? (gNode.opacity * child->opacity()) : child->opacity(),
                child->blendMode()
            });
        }

        if (!gNode.layers.empty()) {
            result.push_back(std::move(gNode));
        }
    }
    return result;
}

void compositeSliceList(
    core::TileCoord coord,
    const std::vector<LayerRenderSlice>& slices,
    std::uint8_t* tileOutRgba8,
    bool startFromCleanZero)
{
    std::size_t startIdx = 0;
    bool foundOpaqueBase = false;

    // 自顶向下寻找完全不透明分块，跳过被完全遮挡的下层像素
    for (std::size_t i = slices.size(); i-- > 0;) {
        const auto& s = slices[i];
        if (s.scaledOffset.isNull()
            && s.blendMode == algo::BlendMode::Normal
            && s.opacity >= 0.9999f) {
            if (auto tile = s.device->tileForRead(coord); tile && tile->isFullyOpaque()) {
                std::memcpy(tileOutRgba8, tile->data(), core::tileByteSize(core::PixelFormat::Rgba8Premul));
                startIdx = i + 1;
                foundOpaqueBase = true;
                break;
            }
        }
    }

    if (!foundOpaqueBase && startFromCleanZero) {
        std::memset(tileOutRgba8, 0, core::tileByteSize(core::PixelFormat::Rgba8Premul));
    }

    if (startIdx >= slices.size()) {
        return;
    }

    const QRect tileWorldRect(
        coord.x * core::kTileSize,
        coord.y * core::kTileSize,
        core::kTileSize,
        core::kTileSize);
    std::uint8_t tempTile[core::kTilePixelCount * 4];

    for (std::size_t i = startIdx; i < slices.size(); ++i) {
        const auto& s = slices[i];
        if (s.scaledOffset.isNull()) {
            auto srcTile = s.device->tileForRead(coord);
            if (!srcTile) {
                continue;
            }
            algo::blendRgba8PremulRow(
                tileOutRgba8,
                srcTile->data(),
                static_cast<std::size_t>(core::kTilePixelCount),
                s.opacity,
                s.blendMode);
        } else {
            const QRect srcRect = tileWorldRect.translated(-s.scaledOffset);
            s.device->readRect(srcRect, tempTile, core::kTileSize * 4);
            algo::blendRgba8PremulRow(
                tileOutRgba8,
                tempTile,
                static_cast<std::size_t>(core::kTilePixelCount),
                s.opacity,
                s.blendMode);
        }
    }
}

// 完整支持 Photoshop 组混合语义：
// - Pass Through (穿透)：子图层直接混合到下方合成结果，不透明度叠乘组不透明度
// - Isolated (隔离，如 Normal/Multiply 等)：先在临时透明缓冲内合成组内所有子图层，再按组不透明度与混合模式整体叠加
void compositeGroupsToTile(
    core::TileCoord coord,
    const std::vector<GroupRenderNode>& groups,
    std::uint8_t* tileOutRgba8)
{
    // 若全部组均为 Pass Through，直接拍平走统一遮挡剔除快路径
    bool allPassThrough = true;
    for (const auto& g : groups) {
        if (!g.passThrough) {
            allPassThrough = false;
            break;
        }
    }

    if (allPassThrough) {
        std::vector<LayerRenderSlice> flat;
        for (const auto& g : groups) {
            flat.insert(flat.end(), g.layers.begin(), g.layers.end());
        }
        compositeSliceList(coord, flat, tileOutRgba8, true);
        return;
    }

    std::memset(tileOutRgba8, 0, core::tileByteSize(core::PixelFormat::Rgba8Premul));
    std::uint8_t groupTileBuf[core::kTilePixelCount * 4];

    for (const auto& g : groups) {
        if (g.passThrough) {
            compositeSliceList(coord, g.layers, tileOutRgba8, false);
        } else {
            compositeSliceList(coord, g.layers, groupTileBuf, true);
            algo::blendRgba8PremulRow(
                tileOutRgba8,
                groupTileBuf,
                static_cast<std::size_t>(core::kTilePixelCount),
                g.opacity,
                g.blendMode);
        }
    }
}

void applyPostEffectsIfRequested(
    const Document& doc,
    CompositeBuffer& out,
    bool applyPostEffects,
    bool exactColorGrading)
{
    if (!applyPostEffects || out.isEmpty()) {
        return;
    }
    if (doc.hasActiveAutoColorPreview()) {
        const auto& preview = doc.autoColorPreview();
        algo::applyAutoColorLutToRgba8Premul(
            out.pixels.data(),
            out.width(),
            out.height(),
            out.bytesPerLine(),
            preview.lut,
            preview.strength01);
    }
    if (doc.hasActiveColorGrading()) {
        const auto& previewLut = doc.colorGradingPreviewLut();
        if (!exactColorGrading && previewLut.isValid()) {
            algo::applyAutoColorLutToRgba8Premul(
                out.pixels.data(),
                out.width(),
                out.height(),
                out.bytesPerLine(),
                previewLut,
                1.0f);
        } else {
            algo::applyColorGradingStackToRgba8Premul(
                out.pixels.data(),
                out.width(),
                out.height(),
                out.bytesPerLine(),
                doc.colorGradingStack());
        }
    }
}

} // namespace

bool DocumentProjection::hasVisibleContent(const Document& doc) const noexcept
{
    for (const auto& group : doc.groups()) {
        if (group && group->isVisible() && group->opacity() > 0.0f && group->hasVisualContent()) {
            return true;
        }
    }
    return false;
}

std::size_t DocumentProjection::chooseMipLevel(const QSize& canvasSize, double displayScale) noexcept
{
    if (!canvasSize.isValid() || canvasSize.isEmpty() || displayScale >= 0.85) {
        return 0;
    }

    std::size_t level = 0;
    int w = canvasSize.width();
    int h = canvasSize.height();
    double scale = 1.0;

    while (w > 256 || h > 256) {
        const double nextScale = scale * 0.5;
        if (nextScale < displayScale * 0.85) {
            break;
        }
        w = std::max(1, (w + 1) / 2);
        h = std::max(1, (h + 1) / 2);
        scale = nextScale;
        ++level;
    }
    return level;
}

QSize DocumentProjection::levelSizeForCanvas(const QSize& canvasSize, std::size_t mipLevel) noexcept
{
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return {};
    }
    int w = canvasSize.width();
    int h = canvasSize.height();
    for (std::size_t i = 0; i < mipLevel; ++i) {
        w = std::max(1, (w + 1) / 2);
        h = std::max(1, (h + 1) / 2);
    }
    return QSize(w, h);
}

CompositeBuffer DocumentProjection::compositeViewportRegion(
    const Document& doc,
    double displayScale,
    const QRect& visibleCanvasRect,
    const QUuid& excludeLayerId) const
{
    const QSize canvasSize = doc.canvasSize();
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return {};
    }

    const QRect clippedCanvas = visibleCanvasRect.intersected(QRect(QPoint(0, 0), canvasSize));
    if (clippedCanvas.isEmpty()) {
        return {};
    }

    std::size_t mipLevel = chooseMipLevel(canvasSize, displayScale);
    // 保证所有可见像素层都具备该金字塔层级，避免不同尺寸图层混用不同倍率导致错位
    for (const auto& group : doc.groups()) {
        if (!group || !group->isVisible()) {
            continue;
        }
        for (const auto& child : group->children()) {
            if (!child || !child->isVisible() || child->type() != LayerType::Raster || !child->hasVisualContent()) {
                continue;
            }
            if (!excludeLayerId.isNull() && child->id() == excludeLayerId) {
                continue;
            }
            const auto* raster = static_cast<const RasterLayer*>(child.get());
            const std::size_t maxLvl = raster->pyramid()->levelCount() > 0
                ? raster->pyramid()->levelCount() - 1
                : 0;
            mipLevel = std::min(mipLevel, maxLvl);
        }
    }

    const QSize lvlSize = levelSizeForCanvas(canvasSize, mipLevel);
    const double scale = 1.0 / static_cast<double>(1ULL << std::min<std::size_t>(mipLevel, 16));

    const int x0 = std::clamp(static_cast<int>(std::floor(clippedCanvas.left() * scale)), 0, lvlSize.width() - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor(clippedCanvas.top() * scale)), 0, lvlSize.height() - 1);
    const int x1 = std::clamp(static_cast<int>(std::ceil((clippedCanvas.right() + 1) * scale)) - 1, x0, lvlSize.width() - 1);
    const int y1 = std::clamp(static_cast<int>(std::ceil((clippedCanvas.bottom() + 1) * scale)) - 1, y0, lvlSize.height() - 1);

    return compositeLevelRegion(doc, mipLevel, QRect(QPoint(x0, y0), QPoint(x1, y1)), true, false, excludeLayerId);
}

CompositeBuffer DocumentProjection::compositeLevelRegion(
    const Document& doc,
    std::size_t mipLevel,
    const QRect& levelRect,
    bool applyPostEffects,
    bool exactColorGrading,
    const QUuid& excludeLayerId) const
{
    CompositeBuffer out;
    const QSize canvasSize = doc.canvasSize();
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return out;
    }

    const QSize lvlSize = levelSizeForCanvas(canvasSize, mipLevel);
    const QRect clipped = levelRect.intersected(QRect(QPoint(0, 0), lvlSize));
    if (clipped.isEmpty()) {
        return out;
    }

    const double scale = 1.0 / static_cast<double>(1ULL << std::min<std::size_t>(mipLevel, 16));
    const std::vector<GroupRenderNode> groups = collectVisibleGroups(doc, mipLevel, scale, excludeLayerId);
    if (groups.empty()) {
        return out;
    }

    out.levelRect = clipped;
    out.levelFullSize = lvlSize;
    out.mipLevel = mipLevel;
    out.scale = scale;
    out.pixels.resize(static_cast<std::size_t>(clipped.width()) * static_cast<std::size_t>(clipped.height()) * 4U);

    const int dstStride = out.bytesPerLine();

    // 单组单可见层零混合直读快路径
    if (groups.size() == 1
        && groups[0].layers.size() == 1
        && groups[0].opacity >= 0.9999f
        && groups[0].layers[0].opacity >= 0.9999f
        && groups[0].layers[0].blendMode == algo::BlendMode::Normal
        && (groups[0].passThrough || groups[0].blendMode == algo::BlendMode::Normal)) {
        const auto& s = groups[0].layers[0];
        const QRect srcRect = clipped.translated(-s.scaledOffset);
        s.device->readRect(srcRect, out.pixels.data(), dstStride);
        applyPostEffectsIfRequested(doc, out, applyPostEffects, exactColorGrading);
        return out;
    }

    const core::TileCoord tStart = core::PaintDevice::pixelToTile(clipped.left(), clipped.top());
    const core::TileCoord tEnd = core::PaintDevice::pixelToTile(clipped.right(), clipped.bottom());

    std::vector<core::TileCoord> tileCoords;
    tileCoords.reserve(static_cast<std::size_t>((tEnd.x - tStart.x + 1) * (tEnd.y - tStart.y + 1)));
    for (int ty = tStart.y; ty <= tEnd.y; ++ty) {
        for (int tx = tStart.x; tx <= tEnd.x; ++tx) {
            tileCoords.push_back(core::TileCoord{tx, ty});
        }
    }

    auto renderRange = [&](std::size_t beginIdx, std::size_t endIdx) {
        std::uint8_t tileBuf[core::kTilePixelCount * 4];
        for (std::size_t i = beginIdx; i < endIdx; ++i) {
            const core::TileCoord coord = tileCoords[i];
            compositeGroupsToTile(coord, groups, tileBuf);

            const QRect tileRect(
                coord.x * core::kTileSize,
                coord.y * core::kTileSize,
                core::kTileSize,
                core::kTileSize);
            const QRect inter = tileRect.intersected(clipped);
            if (inter.isEmpty()) {
                continue;
            }

            const int srcOffX = inter.left() - tileRect.left();
            const int srcOffY = inter.top() - tileRect.top();
            const int dstOffX = inter.left() - clipped.left();
            const int dstOffY = inter.top() - clipped.top();
            const std::size_t copyBytes = static_cast<std::size_t>(inter.width()) * 4U;

            for (int row = 0; row < inter.height(); ++row) {
                const std::uint8_t* srcLine = tileBuf
                    + (static_cast<std::ptrdiff_t>(srcOffY + row) * core::kTileSize + srcOffX) * 4;
                std::uint8_t* dstLine = out.pixels.data()
                    + static_cast<std::ptrdiff_t>(dstOffY + row) * dstStride
                    + static_cast<std::ptrdiff_t>(dstOffX) * 4;
                std::memcpy(dstLine, srcLine, copyBytes);
            }
        }
    };

    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    if (tileCoords.size() >= 24 && hwThreads > 1) {
        const std::size_t workerCount = std::min<std::size_t>(hwThreads, tileCoords.size() / 8);
        std::vector<std::thread> workers;
        workers.reserve(workerCount);
        const std::size_t chunk = (tileCoords.size() + workerCount - 1) / workerCount;
        for (std::size_t w = 0; w < workerCount; ++w) {
            const std::size_t b = w * chunk;
            const std::size_t e = std::min(tileCoords.size(), b + chunk);
            if (b < e) {
                workers.emplace_back(renderRange, b, e);
            }
        }
        for (auto& t : workers) {
            t.join();
        }
    } else {
        renderRange(0, tileCoords.size());
    }

    applyPostEffectsIfRequested(doc, out, applyPostEffects, exactColorGrading);

    return out;
}

CompositeBuffer DocumentProjection::compositeFullResolution(const Document& doc) const
{
    const QSize canvasSize = doc.canvasSize();
    return compositeLevelRegion(
        doc,
        0,
        QRect(QPoint(0, 0), canvasSize),
        /*applyPostEffects=*/true,
        /*exactColorGrading=*/true);
}

std::shared_ptr<core::PaintDevice> DocumentProjection::compositeFullToDevice(
    const Document& doc,
    bool activeLayerOnly,
    bool applyPostEffects) const
{
    const QSize canvasSize = doc.canvasSize();
    auto outDev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return outDev;
    }

    const bool needAutoColor = applyPostEffects && doc.hasActiveAutoColorPreview();
    const bool needColorGrading = applyPostEffects && doc.hasActiveColorGrading();
    const bool needPost = needAutoColor || needColorGrading;

    if (activeLayerOnly) {
        auto group = doc.activeGroup();
        auto layer = doc.activeLayer();
        if (!group || !layer || layer->type() != LayerType::Raster || !layer->hasVisualContent()) {
            return outDev;
        }
        const auto* raster = static_cast<const RasterLayer*>(layer.get());
        auto srcDev = raster->paintDeviceForRead();
        if (!srcDev || srcDev->allocatedTileCount() == 0) {
            return outDev;
        }
        const QPoint totalOff = group->offset() + raster->offset();
        const float op = raster->opacity();
        if (totalOff.isNull() && op >= 0.9999f && !needPost) {
            return srcDev->cloneShallow();
        }

        const int w = canvasSize.width();
        const int h = canvasSize.height();
        constexpr int kBandH = core::kTileSize;
        std::vector<std::uint8_t> bandBuf(static_cast<std::size_t>(w) * kBandH * 4U);
        for (int y = 0; y < h; y += kBandH) {
            const int curH = std::min(kBandH, h - y);
            const QRect bandRect(0, y, w, curH);
            srcDev->readRect(bandRect.translated(-totalOff), bandBuf.data(), w * 4);
            if (op < 0.9999f) {
                for (int r = 0; r < curH; ++r) {
                    std::uint8_t* p = bandBuf.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(w) * 4U;
                    for (int i = 0; i < w * 4; ++i) {
                        p[i] = static_cast<std::uint8_t>(std::lround(p[i] * op));
                    }
                }
            }
            if (needAutoColor) {
                const auto& prev = doc.autoColorPreview();
                algo::applyAutoColorLutToRgba8Premul(bandBuf.data(), w, curH, w * 4, prev.lut, prev.strength01);
            }
            if (needColorGrading) {
                algo::applyColorGradingStackToRgba8Premul(bandBuf.data(), w, curH, w * 4, doc.colorGradingStack());
            }
            outDev->writeRect(bandRect, bandBuf.data(), w * 4);
        }
        return outDev;
    }

    const std::vector<GroupRenderNode> groups = collectVisibleGroups(doc, 0, 1.0);
    if (groups.empty()) {
        return outDev;
    }

    // 单层零偏移无后效：O(N_tiles) 零像素拷贝快路径（1GB 大图 < 1ms！）
    if (!needPost
        && groups.size() == 1
        && groups[0].layers.size() == 1
        && groups[0].opacity >= 0.9999f
        && groups[0].layers[0].opacity >= 0.9999f
        && groups[0].layers[0].blendMode == algo::BlendMode::Normal
        && groups[0].layers[0].scaledOffset.isNull()
        && (groups[0].passThrough || groups[0].blendMode == algo::BlendMode::Normal)) {
        return groups[0].layers[0].device->cloneShallow();
    }

    const int w = canvasSize.width();
    const int h = canvasSize.height();
    constexpr int kBandH = core::kTileSize;
    for (int y = 0; y < h; y += kBandH) {
        const int curH = std::min(kBandH, h - y);
        const QRect bandRect(0, y, w, curH);
        const CompositeBuffer band = compositeLevelRegion(
            doc,
            0,
            bandRect,
            applyPostEffects,
            /*exactColorGrading=*/true);
        if (!band.isEmpty()) {
            outDev->writeRect(bandRect, band.pixels.data(), band.bytesPerLine());
        }
    }
    return outDev;
}

CompositeBuffer DocumentProjection::compositeSampleRegion(
    const Document& doc,
    SampleScope scope,
    const QUuid& activeGroupId,
    const QUuid& activeLayerId,
    const QRect& canvasRect) const
{
    CompositeBuffer out;
    const QSize canvasSize = doc.canvasSize();
    if (!canvasRect.isValid() || canvasRect.isEmpty() || !canvasSize.isValid() || canvasSize.isEmpty()) {
        return out;
    }

    out.levelRect = canvasRect;
    out.levelFullSize = canvasSize;
    out.mipLevel = 0;
    out.scale = 1.0;
    const int dstStride = canvasRect.width() * 4;
    out.pixels.assign(static_cast<std::size_t>(canvasRect.height()) * static_cast<std::size_t>(dstStride), 0);

    // 1. 当前图层快路径：直接读取该活动栅格层的原始分块像素（含组+层偏移）
    if (scope == SampleScope::CurrentLayer) {
        auto group = doc.findGroup(activeGroupId);
        if (!group) {
            return out;
        }
        auto child = group->findChild(activeLayerId);
        if (!child || child->type() != LayerType::Raster || !child->hasVisualContent()) {
            return out;
        }
        const auto* raster = static_cast<const RasterLayer*>(child.get());
        const QPoint totalOff = group->offset() + raster->offset();
        raster->paintDeviceForRead()->readRect(canvasRect.translated(-totalOff), out.pixels.data(), dstStride);
        return out;
    }

    // 2. 所有图层 / 当前和下方图层：收集目标范围内的可见层并仅合成涉及的少量 64x64 分块
    std::vector<GroupRenderNode> groups;
    if (scope == SampleScope::AllLayers) {
        groups = collectVisibleGroups(doc, 0, 1.0);
    } else {
        // CurrentAndBelow：按 Z 轴从底到顶收集，遍历至 activeLayerId（含）即停止
        bool reachedTarget = false;
        for (const auto& group : doc.groups()) {
            if (!group || !group->isVisible() || group->opacity() <= 0.0f) {
                if (group && group->id() == activeGroupId) {
                    break;
                }
                continue;
            }
            GroupRenderNode gNode;
            gNode.passThrough = group->isPassThrough();
            gNode.opacity = group->opacity();
            gNode.blendMode = group->blendMode();
            const QPoint groupOff = group->offset();

            for (const auto& child : group->children()) {
                const bool isTarget = (group->id() == activeGroupId && child && child->id() == activeLayerId);
                if (child && child->isVisible() && child->opacity() > 0.0f
                    && child->type() == LayerType::Raster && child->hasVisualContent()) {
                    const auto* raster = static_cast<const RasterLayer*>(child.get());
                    auto dev = raster->paintDeviceForRead();
                    if (dev && dev->allocatedTileCount() > 0) {
                        gNode.layers.push_back(LayerRenderSlice{
                            std::move(dev),
                            groupOff + child->offset(),
                            gNode.passThrough ? (gNode.opacity * child->opacity()) : child->opacity(),
                            child->blendMode()
                        });
                    }
                }
                if (isTarget) {
                    reachedTarget = true;
                    break;
                }
            }
            if (!gNode.layers.empty()) {
                groups.push_back(std::move(gNode));
            }
            if (reachedTarget) {
                break;
            }
        }
    }

    if (groups.empty()) {
        return out;
    }

    const QRect clipped = canvasRect.intersected(QRect(QPoint(0, 0), canvasSize));
    if (clipped.isEmpty()) {
        return out;
    }

    const core::TileCoord tStart = core::PaintDevice::pixelToTile(clipped.left(), clipped.top());
    const core::TileCoord tEnd = core::PaintDevice::pixelToTile(clipped.right(), clipped.bottom());
    std::uint8_t tileBuf[core::kTilePixelCount * 4];

    for (int ty = tStart.y; ty <= tEnd.y; ++ty) {
        for (int tx = tStart.x; tx <= tEnd.x; ++tx) {
            const core::TileCoord coord{tx, ty};
            compositeGroupsToTile(coord, groups, tileBuf);

            const QRect tileRect(tx * core::kTileSize, ty * core::kTileSize, core::kTileSize, core::kTileSize);
            const QRect inter = tileRect.intersected(clipped);
            if (inter.isEmpty()) {
                continue;
            }

            const int srcOffX = inter.left() - tileRect.left();
            const int srcOffY = inter.top() - tileRect.top();
            const int dstOffX = inter.left() - canvasRect.left();
            const int dstOffY = inter.top() - canvasRect.top();
            const std::size_t copyBytes = static_cast<std::size_t>(inter.width()) * 4U;

            for (int row = 0; row < inter.height(); ++row) {
                const std::uint8_t* srcLine = tileBuf
                    + (static_cast<std::ptrdiff_t>(srcOffY + row) * core::kTileSize + srcOffX) * 4;
                std::uint8_t* dstLine = out.pixels.data()
                    + static_cast<std::ptrdiff_t>(dstOffY + row) * dstStride
                    + static_cast<std::ptrdiff_t>(dstOffX) * 4;
                std::memcpy(dstLine, srcLine, copyBytes);
            }
        }
    }

    return out;
}

algo::SelectionMaskResult DocumentProjection::buildColorRangeMask(
    const Document& doc,
    const algo::ColorRangeParams& params,
    algo::SelectionCombineMode combineMode) const
{
    algo::SelectionMaskResult result;
    result.maskDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);

    const QSize canvasSize = doc.canvasSize();
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return result;
    }

    const int canvasW = canvasSize.width();
    const int canvasH = canvasSize.height();
    const int tilesX = (canvasW + core::kTileSize - 1) / core::kTileSize;
    const int tilesY = (canvasH + core::kTileSize - 1) / core::kTileSize;

    const std::vector<GroupRenderNode> groups = collectVisibleGroups(doc, 0, 1.0);
    std::shared_ptr<const core::PaintDevice> directSingleDevice;
    if (groups.size() == 1
        && groups[0].passThrough
        && groups[0].layers.size() == 1
        && groups[0].layers[0].scaledOffset.isNull()
        && groups[0].layers[0].opacity >= 0.9999f) {
        directSingleDevice = groups[0].layers[0].device;
    }

    const algo::PreparedColorRangeEvaluator evaluator(params, canvasSize);
    const bool hasOldSel = !doc.selection()->isEmpty() && doc.selection()->alphaDevice() != nullptr;
    const std::shared_ptr<const core::PaintDevice> oldMask = hasOldSel ? doc.selection()->alphaDevice() : nullptr;

    // 所有 100% 满选中的内部 64x64 分块共享同一个 4KB COW Tile，大幅降低内存占用
    auto fullAlphaTile = std::make_shared<core::Tile>(core::PixelFormat::Alpha8, false);
    std::memset(fullAlphaTile->data(), 255, core::kTilePixelCount);
    fullAlphaTile->setFullyOpaque(true);

    struct WorkerOutput {
        std::vector<std::pair<core::TileCoord, std::shared_ptr<core::Tile>>> tiles;
        int minX = INT_MAX;
        int minY = INT_MAX;
        int maxX = INT_MIN;
        int maxY = INT_MIN;
    };

    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    const std::size_t workerCount = (tilesX * tilesY >= 16 && hwThreads > 1)
        ? std::min<std::size_t>(hwThreads, static_cast<std::size_t>(tilesY))
        : 1U;

    std::vector<WorkerOutput> workerOutputs(workerCount);

    auto processRowRange = [&](std::size_t workerIdx, int tyBegin, int tyEnd) {
        WorkerOutput& out = workerOutputs[workerIdx];
        std::uint8_t tileRgba[core::kTilePixelCount * 4];
        std::uint8_t alphaBuf[core::kTilePixelCount];

        for (int ty = tyBegin; ty < tyEnd; ++ty) {
            const int baseY = ty * core::kTileSize;
            const int validH = std::min(core::kTileSize, canvasH - baseY);

            for (int tx = 0; tx < tilesX; ++tx) {
                const int baseX = tx * core::kTileSize;
                const int validW = std::min(core::kTileSize, canvasW - baseX);
                const core::TileCoord coord{tx, ty};
                const bool isFullTile = (validW == core::kTileSize && validH == core::kTileSize);

                algo::ColorRangeBlockFlags flags{};
                bool evaluated = false;

                if (directSingleDevice) {
                    auto srcTile = directSingleDevice->tileForRead(coord);
                    if (srcTile) {
                        flags = evaluator.evaluateBlock(
                            srcTile->data(),
                            validW,
                            validH,
                            core::kTileSize * 4,
                            QPoint(baseX, baseY),
                            alphaBuf,
                            core::kTileSize);
                        evaluated = true;
                    }
                } else if (!groups.empty()) {
                    compositeGroupsToTile(coord, groups, tileRgba);
                    flags = evaluator.evaluateBlock(
                        tileRgba,
                        validW,
                        validH,
                        core::kTileSize * 4,
                        QPoint(baseX, baseY),
                        alphaBuf,
                        core::kTileSize);
                    evaluated = true;
                }

                if (!evaluated) {
                    const std::uint8_t emptyVal = evaluator.isInvert() ? 255 : 0;
                    if (combineMode == algo::SelectionCombineMode::Replace && emptyVal == 0) {
                        continue;
                    }
                    for (int y = 0; y < validH; ++y) {
                        std::memset(alphaBuf + static_cast<std::ptrdiff_t>(y) * core::kTileSize, emptyVal, static_cast<std::size_t>(validW));
                    }
                    flags.anyNonZero = (emptyVal != 0);
                    flags.allOpaque = (emptyVal == 255);
                }

                // 若与现有选区做布尔运算，在 4KB L1 栈缓冲中原地合并
                if (combineMode != algo::SelectionCombineMode::Replace) {
                    auto oldTile = oldMask ? oldMask->tileForRead(coord) : nullptr;
                    if (!oldTile) {
                        if (combineMode == algo::SelectionCombineMode::Subtract
                            || combineMode == algo::SelectionCombineMode::Intersect) {
                            continue;
                        }
                        // Add + 空旧分块 -> 直接保留 alphaBuf
                    } else {
                        const std::uint8_t* oData = oldTile->data();
                        flags.anyNonZero = false;
                        flags.allOpaque = true;
                        for (int y = 0; y < validH; ++y) {
                            std::uint8_t* aRow = alphaBuf + static_cast<std::ptrdiff_t>(y) * core::kTileSize;
                            const std::uint8_t* oRow = oData + static_cast<std::ptrdiff_t>(y) * core::kTileSize;
                            for (int x = 0; x < validW; ++x) {
                                const int o = oRow[x];
                                const int r = aRow[x];
                                std::uint8_t v = 0;
                                if (combineMode == algo::SelectionCombineMode::Add) {
                                    v = static_cast<std::uint8_t>(std::max(o, r));
                                } else if (combineMode == algo::SelectionCombineMode::Subtract) {
                                    v = static_cast<std::uint8_t>(std::max(0, o - r));
                                } else {
                                    v = static_cast<std::uint8_t>((o * r + 127) / 255);
                                }
                                aRow[x] = v;
                                if (v != 0) {
                                    flags.anyNonZero = true;
                                }
                                if (v != 255) {
                                    flags.allOpaque = false;
                                }
                            }
                        }
                    }
                }

                if (!flags.anyNonZero) {
                    continue;
                }

                if (flags.allOpaque && isFullTile) {
                    out.tiles.emplace_back(coord, fullAlphaTile);
                    out.minX = std::min(out.minX, baseX);
                    out.maxX = std::max(out.maxX, baseX + core::kTileSize - 1);
                    out.minY = std::min(out.minY, baseY);
                    out.maxY = std::max(out.maxY, baseY + core::kTileSize - 1);
                    continue;
                }

                auto newTile = std::make_shared<core::Tile>(core::PixelFormat::Alpha8, !isFullTile);
                std::uint8_t* dstData = newTile->data();
                if (isFullTile) {
                    std::memcpy(dstData, alphaBuf, core::kTilePixelCount);
                } else {
                    for (int y = 0; y < validH; ++y) {
                        std::memcpy(
                            dstData + static_cast<std::ptrdiff_t>(y) * core::kTileSize,
                            alphaBuf + static_cast<std::ptrdiff_t>(y) * core::kTileSize,
                            static_cast<std::size_t>(validW));
                    }
                }
                newTile->setFullyOpaque(flags.allOpaque && isFullTile);
                out.tiles.emplace_back(coord, std::move(newTile));

                for (int y = 0; y < validH; ++y) {
                    const std::uint8_t* row = alphaBuf + static_cast<std::ptrdiff_t>(y) * core::kTileSize;
                    for (int x = 0; x < validW; ++x) {
                        if (row[x] != 0) {
                            out.minX = std::min(out.minX, baseX + x);
                            out.maxX = std::max(out.maxX, baseX + x);
                            out.minY = std::min(out.minY, baseY + y);
                            out.maxY = std::max(out.maxY, baseY + y);
                        }
                    }
                }
            }
        }
    };

    if (workerCount > 1) {
        std::vector<std::thread> workers;
        workers.reserve(workerCount);
        const int rowsPerWorker = (tilesY + static_cast<int>(workerCount) - 1) / static_cast<int>(workerCount);
        for (std::size_t w = 0; w < workerCount; ++w) {
            const int b = static_cast<int>(w) * rowsPerWorker;
            const int e = std::min(tilesY, b + rowsPerWorker);
            if (b < e) {
                workers.emplace_back(processRowRange, w, b, e);
            }
        }
        for (auto& t : workers) {
            t.join();
        }
    } else {
        processRowRange(0, 0, tilesY);
    }

    std::size_t totalTiles = 0;
    int minX = INT_MAX;
    int minY = INT_MAX;
    int maxX = INT_MIN;
    int maxY = INT_MIN;
    for (const auto& wo : workerOutputs) {
        totalTiles += wo.tiles.size();
        minX = std::min(minX, wo.minX);
        minY = std::min(minY, wo.minY);
        maxX = std::max(maxX, wo.maxX);
        maxY = std::max(maxY, wo.maxY);
    }

    result.maskDevice->reserveTiles(totalTiles);
    for (auto& wo : workerOutputs) {
        for (auto& kv : wo.tiles) {
            result.maskDevice->setTile(kv.first, std::move(kv.second));
        }
    }
    if (minX <= maxX && minY <= maxY) {
        result.bounds = QRect(QPoint(minX, minY), QPoint(maxX, maxY));
    }
    return result;
}

} // namespace yh::doc
