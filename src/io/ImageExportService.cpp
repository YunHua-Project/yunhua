#include "io/ImageExportService.h"

#include "core/Tile.h"
#include "document/DocumentProjection.h"
#include "document/LayerNode.h"
#include "document/SelectionMask.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QImageWriter>
#include <QSaveFile>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <thread>

namespace yh::io {

namespace {

constexpr int kStreamBandHeight = core::kTileSize; // 64px，严格对齐内存 64x64 分块

const std::array<std::uint32_t, 256>& unpremulScaleTable() noexcept
{
    static const std::array<std::uint32_t, 256> kTable = []() {
        std::array<std::uint32_t, 256> tbl{};
        tbl[0] = 0;
        for (std::uint32_t a = 1; a < 256; ++a) {
            // (255 << 16) / a，保证 (c * scale + (1 << 15)) >> 16 与 round(c * 255 / a) 精确一致
            tbl[a] = ((255U << 16U) + (a >> 1U)) / a;
        }
        return tbl;
    }();
    return kTable;
}

void compositeSliceList(
    core::TileCoord coord,
    const std::vector<ImageExportSnapshot::LayerSlice>& slices,
    std::uint8_t* tileOutRgba8,
    bool startFromCleanZero)
{
    std::size_t startIdx = 0;
    bool foundOpaqueBase = false;

    for (std::size_t i = slices.size(); i-- > 0;) {
        const auto& s = slices[i];
        if (s.offset.isNull()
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
        if (s.offset.isNull()) {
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
            const QRect srcRect = tileWorldRect.translated(-s.offset);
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

void compositeGroupsToTile(
    core::TileCoord coord,
    const std::vector<ImageExportSnapshot::GroupSlice>& groups,
    std::uint8_t* tileOutRgba8)
{
    bool allPassThrough = true;
    for (const auto& g : groups) {
        if (!g.passThrough) {
            allPassThrough = false;
            break;
        }
    }

    if (allPassThrough) {
        std::vector<ImageExportSnapshot::LayerSlice> flat;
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

// 渲染快照中的一个水平像素带到预乘 RGBA8 缓冲区（多线程分块 + 精确校色/调色 + 可选选区遮罩）
void renderSnapshotBandPremul(
    const ImageExportSnapshot& snap,
    const QRect& bandCanvasRect,
    bool applyPostEffects,
    std::uint8_t* outPremulRgba,
    int outStride)
{
    const int bw = bandCanvasRect.width();
    const int bh = bandCanvasRect.height();
    if (bw <= 0 || bh <= 0) {
        return;
    }

    if (snap.groups.empty()) {
        for (int y = 0; y < bh; ++y) {
            std::memset(
                outPremulRgba + static_cast<std::size_t>(y) * static_cast<std::size_t>(outStride),
                0,
                static_cast<std::size_t>(bw) * 4U);
        }
        return;
    }

    // 单组单可见层零混合直读快路径
    if (snap.groups.size() == 1
        && snap.groups[0].layers.size() == 1
        && snap.groups[0].opacity >= 0.9999f
        && snap.groups[0].layers[0].opacity >= 0.9999f
        && snap.groups[0].layers[0].blendMode == algo::BlendMode::Normal
        && (snap.groups[0].passThrough || snap.groups[0].blendMode == algo::BlendMode::Normal)) {
        const auto& s = snap.groups[0].layers[0];
        s.device->readRect(bandCanvasRect.translated(-s.offset), outPremulRgba, outStride);
    } else {
        const core::TileCoord tStart = core::PaintDevice::pixelToTile(bandCanvasRect.left(), bandCanvasRect.top());
        const core::TileCoord tEnd = core::PaintDevice::pixelToTile(bandCanvasRect.right(), bandCanvasRect.bottom());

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
                compositeGroupsToTile(coord, snap.groups, tileBuf);

                const QRect tileRect(
                    coord.x * core::kTileSize,
                    coord.y * core::kTileSize,
                    core::kTileSize,
                    core::kTileSize);
                const QRect inter = tileRect.intersected(bandCanvasRect);
                if (inter.isEmpty()) {
                    continue;
                }

                const int srcOffX = inter.left() - tileRect.left();
                const int srcOffY = inter.top() - tileRect.top();
                const int dstOffX = inter.left() - bandCanvasRect.left();
                const int dstOffY = inter.top() - bandCanvasRect.top();
                const std::size_t copyBytes = static_cast<std::size_t>(inter.width()) * 4U;

                for (int row = 0; row < inter.height(); ++row) {
                    const std::uint8_t* srcLine = tileBuf
                        + (static_cast<std::ptrdiff_t>(srcOffY + row) * core::kTileSize + srcOffX) * 4;
                    std::uint8_t* dstLine = outPremulRgba
                        + static_cast<std::ptrdiff_t>(dstOffY + row) * outStride
                        + static_cast<std::ptrdiff_t>(dstOffX) * 4;
                    std::memcpy(dstLine, srcLine, copyBytes);
                }
            }
        };

        const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
        if (tileCoords.size() >= 16 && hwThreads > 1) {
            const std::size_t workerCount = std::min<std::size_t>(hwThreads, tileCoords.size() / 4);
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
    }

    // 精确应用非破坏性自动校色 3D LUT 与四段式调色栈（点运算，按带求值与全图 100% 比特一致）
    if (applyPostEffects) {
        if (snap.autoColorPreview.enabled
            && snap.autoColorPreview.lut.isValid()
            && snap.autoColorPreview.strength01 > 0.0f) {
            algo::applyAutoColorLutToRgba8Premul(
                outPremulRgba,
                bw,
                bh,
                outStride,
                snap.autoColorPreview.lut,
                snap.autoColorPreview.strength01);
        }
        if (snap.hasActiveColorGrading) {
            algo::applyColorGradingStackToRgba8Premul(
                outPremulRgba,
                bw,
                bh,
                outStride,
                snap.colorGradingStack);
        }
    }

    // 若按选区范围导出，精确应用选区羽化 Alpha 遮罩
    if (snap.scope == ExportRegionScope::SelectionBounds && snap.selectionMask) {
        std::vector<std::uint8_t> maskBuf(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh), 0);
        snap.selectionMask->readRect(bandCanvasRect, maskBuf.data(), bw);

        for (int y = 0; y < bh; ++y) {
            std::uint8_t* pxRow = outPremulRgba + static_cast<std::size_t>(y) * static_cast<std::size_t>(outStride);
            const std::uint8_t* mRow = maskBuf.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(bw);
            for (int x = 0; x < bw; ++x) {
                const std::uint8_t ma = mRow[x];
                if (ma == 255) {
                    continue;
                }
                std::uint8_t* p = pxRow + static_cast<std::size_t>(x) * 4U;
                if (ma == 0) {
                    p[0] = 0;
                    p[1] = 0;
                    p[2] = 0;
                    p[3] = 0;
                } else {
                    p[0] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(p[0]) * ma + 127U) / 255U);
                    p[1] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(p[1]) * ma + 127U) / 255U);
                    p[2] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(p[2]) * ma + 127U) / 255U);
                    p[3] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(p[3]) * ma + 127U) / 255U);
                }
            }
        }
    }
}

void convertPremulBandToOutput(
    const std::uint8_t* srcPremul,
    int srcStride,
    std::uint8_t* dstPixels,
    int dstStride,
    int width,
    int height,
    bool wantAlpha,
    const QColor& matteColor)
{
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* sRow = srcPremul + static_cast<std::size_t>(y) * static_cast<std::size_t>(srcStride);
        std::uint8_t* dRow = dstPixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(dstStride);
        if (wantAlpha) {
            ImageExportService::unpremultiplyRowToRgba8(sRow, dRow, width);
        } else {
            ImageExportService::flattenPremulRowToRgb8(sRow, dRow, width, matteColor);
        }
    }
}

void applyDpiToImage(QImage& img, double dpi)
{
    if (dpi > 0.0 && !img.isNull()) {
        const int dpm = std::max(1, static_cast<int>(std::lround(dpi / 0.0254)));
        img.setDotsPerMeterX(dpm);
        img.setDotsPerMeterY(dpm);
    }
}

QByteArray qtWriterFormatTag(ExportImageFormat format)
{
    switch (format) {
    case ExportImageFormat::Png:
        return QByteArrayLiteral("png");
    case ExportImageFormat::Jpeg:
        return QByteArrayLiteral("jpeg");
    case ExportImageFormat::Webp:
        return QByteArrayLiteral("webp");
    case ExportImageFormat::Bmp:
        return QByteArrayLiteral("bmp");
    case ExportImageFormat::Tiff:
        return QByteArrayLiteral("tiff");
    }
    return QByteArrayLiteral("png");
}

bool writeNonTiffAtomic(
    const QImage& outImage,
    const QString& filePath,
    const ImageExportOptions& options,
    QString* errorOut)
{
    QSaveFile saveFile(filePath);
    if (!saveFile.open(QIODevice::WriteOnly)) {
        if (errorOut) {
            *errorOut = saveFile.errorString();
        }
        return false;
    }

    QImageWriter writer(&saveFile, qtWriterFormatTag(options.format));
    switch (options.format) {
    case ExportImageFormat::Png:
        writer.setCompression(std::clamp(options.pngCompression, 0, 9));
        break;
    case ExportImageFormat::Jpeg:
        writer.setQuality(std::clamp(options.quality, 1, 100));
        break;
    case ExportImageFormat::Webp:
        if (options.webpLossless) {
            // Qt 6 qwebp 插件在 quality == 100 时启用无损 WebP 编码
            writer.setQuality(100);
        } else {
            writer.setQuality(std::clamp(options.quality, 1, 99));
        }
        break;
    case ExportImageFormat::Bmp:
    case ExportImageFormat::Tiff:
        break;
    }

    if (!writer.write(outImage)) {
        const QString err = writer.errorString();
        saveFile.cancelWriting();
        if (errorOut) {
            *errorOut = err.isEmpty() ? QStringLiteral("图像编码写入失败。") : err;
        }
        return false;
    }

    if (!saveFile.commit()) {
        if (errorOut) {
            *errorOut = saveFile.errorString();
        }
        return false;
    }
    return true;
}

} // namespace

ExportImageFormat ImageExportService::formatFromFilePath(
    const QString& filePath,
    ExportImageFormat fallback)
{
    const QString ext = QFileInfo(filePath).suffix().toLower();
    if (ext == QStringLiteral("tif") || ext == QStringLiteral("tiff")) {
        return ExportImageFormat::Tiff;
    }
    if (ext == QStringLiteral("png")) {
        return ExportImageFormat::Png;
    }
    if (ext == QStringLiteral("jpg") || ext == QStringLiteral("jpeg")) {
        return ExportImageFormat::Jpeg;
    }
    if (ext == QStringLiteral("webp")) {
        return ExportImageFormat::Webp;
    }
    if (ext == QStringLiteral("bmp")) {
        return ExportImageFormat::Bmp;
    }
    return fallback;
}

QString ImageExportService::defaultExtension(ExportImageFormat format)
{
    switch (format) {
    case ExportImageFormat::Tiff:
        return QStringLiteral("tif");
    case ExportImageFormat::Png:
        return QStringLiteral("png");
    case ExportImageFormat::Jpeg:
        return QStringLiteral("jpg");
    case ExportImageFormat::Webp:
        return QStringLiteral("webp");
    case ExportImageFormat::Bmp:
        return QStringLiteral("bmp");
    }
    return QStringLiteral("tif");
}

QString ImageExportService::formatDisplayName(ExportImageFormat format)
{
    switch (format) {
    case ExportImageFormat::Tiff:
        return QStringLiteral("TIFF (无损归档推荐)");
    case ExportImageFormat::Png:
        return QStringLiteral("PNG (无损 / 支持透明)");
    case ExportImageFormat::Jpeg:
        return QStringLiteral("JPEG (高压缩比 / 照片)");
    case ExportImageFormat::Webp:
        return QStringLiteral("WebP (现代网页 / 可选无损)");
    case ExportImageFormat::Bmp:
        return QStringLiteral("BMP (无压缩位图)");
    }
    return QStringLiteral("TIFF");
}

QString ImageExportService::fileDialogFilterForFormat(ExportImageFormat format)
{
    switch (format) {
    case ExportImageFormat::Tiff:
        return QStringLiteral("TIFF 图像 (*.tif *.tiff)");
    case ExportImageFormat::Png:
        return QStringLiteral("PNG 图像 (*.png)");
    case ExportImageFormat::Jpeg:
        return QStringLiteral("JPEG 图像 (*.jpg *.jpeg)");
    case ExportImageFormat::Webp:
        return QStringLiteral("WebP 图像 (*.webp)");
    case ExportImageFormat::Bmp:
        return QStringLiteral("BMP 图像 (*.bmp)");
    }
    return QStringLiteral("TIFF 图像 (*.tif *.tiff)");
}

bool ImageExportService::formatSupportsAlpha(ExportImageFormat format) noexcept
{
    return format == ExportImageFormat::Tiff
        || format == ExportImageFormat::Png
        || format == ExportImageFormat::Webp;
}

QString ImageExportService::ensureMatchingExtension(const QString& filePath, ExportImageFormat format)
{
    if (filePath.trimmed().isEmpty()) {
        return filePath;
    }
    const QString ext = QFileInfo(filePath).suffix().toLower();
    switch (format) {
    case ExportImageFormat::Tiff:
        if (ext == QStringLiteral("tif") || ext == QStringLiteral("tiff")) {
            return filePath;
        }
        break;
    case ExportImageFormat::Png:
        if (ext == QStringLiteral("png")) {
            return filePath;
        }
        break;
    case ExportImageFormat::Jpeg:
        if (ext == QStringLiteral("jpg") || ext == QStringLiteral("jpeg")) {
            return filePath;
        }
        break;
    case ExportImageFormat::Webp:
        if (ext == QStringLiteral("webp")) {
            return filePath;
        }
        break;
    case ExportImageFormat::Bmp:
        if (ext == QStringLiteral("bmp")) {
            return filePath;
        }
        break;
    }
    if (ext.isEmpty()) {
        return filePath + QStringLiteral(".") + defaultExtension(format);
    }
    return filePath;
}

void ImageExportService::unpremultiplyRowToRgba8(
    const std::uint8_t* srcPremul,
    std::uint8_t* dstStraightRgba,
    int pixelCount) noexcept
{
    const auto& scaleTbl = unpremulScaleTable();
    for (int x = 0; x < pixelCount; ++x) {
        const std::uint8_t* s = srcPremul + static_cast<std::size_t>(x) * 4U;
        std::uint8_t* d = dstStraightRgba + static_cast<std::size_t>(x) * 4U;
        const std::uint8_t a = s[3];
        if (a == 255) {
            d[0] = s[0];
            d[1] = s[1];
            d[2] = s[2];
            d[3] = 255;
        } else if (a == 0) {
            d[0] = 0;
            d[1] = 0;
            d[2] = 0;
            d[3] = 0;
        } else {
            const std::uint32_t sc = scaleTbl[a];
            const std::uint32_t r = (static_cast<std::uint32_t>(s[0]) * sc + 32768U) >> 16U;
            const std::uint32_t g = (static_cast<std::uint32_t>(s[1]) * sc + 32768U) >> 16U;
            const std::uint32_t b = (static_cast<std::uint32_t>(s[2]) * sc + 32768U) >> 16U;
            d[0] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, r));
            d[1] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, g));
            d[2] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, b));
            d[3] = a;
        }
    }
}

void ImageExportService::flattenPremulRowToRgb8(
    const std::uint8_t* srcPremul,
    std::uint8_t* dstRgb,
    int pixelCount,
    const QColor& matteColor) noexcept
{
    const QColor opaqueMatte = matteColor.isValid() ? matteColor : QColor(Qt::white);
    const std::uint32_t mr = static_cast<std::uint32_t>(opaqueMatte.red());
    const std::uint32_t mg = static_cast<std::uint32_t>(opaqueMatte.green());
    const std::uint32_t mb = static_cast<std::uint32_t>(opaqueMatte.blue());

    for (int x = 0; x < pixelCount; ++x) {
        const std::uint8_t* s = srcPremul + static_cast<std::size_t>(x) * 4U;
        std::uint8_t* d = dstRgb + static_cast<std::size_t>(x) * 3U;
        const std::uint32_t a = s[3];
        if (a == 255U) {
            d[0] = s[0];
            d[1] = s[1];
            d[2] = s[2];
        } else if (a == 0U) {
            d[0] = static_cast<std::uint8_t>(mr);
            d[1] = static_cast<std::uint8_t>(mg);
            d[2] = static_cast<std::uint8_t>(mb);
        } else {
            const std::uint32_t inv = 255U - a;
            d[0] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, s[0] + (mr * inv + 127U) / 255U));
            d[1] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, s[1] + (mg * inv + 127U) / 255U));
            d[2] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, s[2] + (mb * inv + 127U) / 255U));
        }
    }
}

ImageExportSnapshot ImageExportService::captureSnapshot(
    const doc::Document& document,
    ExportRegionScope scope)
{
    ImageExportSnapshot snap;
    snap.canvasSize = document.canvasSize();
    snap.documentDpi = document.dpi();
    snap.scope = scope;
    snap.sourceRect = QRect(QPoint(0, 0), snap.canvasSize);
    snap.autoColorPreview = document.autoColorPreview();
    snap.colorGradingStack = document.colorGradingStack();
    snap.hasActiveColorGrading = document.hasActiveColorGrading();

    if (scope == ExportRegionScope::SelectionBounds
        && document.selection()
        && !document.selection()->isEmpty()
        && document.selection()->alphaDevice()) {
        const QRect selClipped = document.selection()->bounds().intersected(snap.sourceRect);
        if (!selClipped.isEmpty()) {
            snap.sourceRect = selClipped;
            snap.selectionMask = document.selection()->alphaDevice()->cloneShallow();
        } else {
            snap.scope = ExportRegionScope::WholeCanvas;
        }
    } else if (scope == ExportRegionScope::SelectionBounds) {
        snap.scope = ExportRegionScope::WholeCanvas;
    }

    auto appendRasterLayer = [](ImageExportSnapshot::GroupSlice& gNode,
                                const doc::RasterLayer* raster,
                                const QPoint& groupOffset,
                                float effOpacity,
                                algo::BlendMode mode) {
        if (!raster || !raster->hasVisualContent() || effOpacity <= 0.0f) {
            return;
        }
        auto dev = raster->paintDeviceForRead();
        if (!dev || dev->allocatedTileCount() == 0) {
            return;
        }
        gNode.layers.push_back(ImageExportSnapshot::LayerSlice{
            dev->cloneShallow(), // O(tileCount) 仅复制共享指针，零像素拷贝，100% 线程隔离
            groupOffset + raster->offset(),
            effOpacity,
            mode
        });
    };

    if (scope == ExportRegionScope::ActiveLayerOnly) {
        if (auto activeGroup = document.activeGroup()) {
            if (auto activeLayer = document.activeLayer();
                activeLayer && activeLayer->type() == doc::LayerType::Raster) {
                ImageExportSnapshot::GroupSlice gNode;
                gNode.passThrough = true;
                gNode.opacity = 1.0f;
                gNode.blendMode = algo::BlendMode::Normal;
                const auto* raster = static_cast<const doc::RasterLayer*>(activeLayer.get());
                appendRasterLayer(gNode, raster, activeGroup->offset(), raster->opacity(), algo::BlendMode::Normal);
                if (!gNode.layers.empty()) {
                    snap.groups.push_back(std::move(gNode));
                }
            } else {
                // 若当前选中的是组节点，则导出该组内可见图层
                ImageExportSnapshot::GroupSlice gNode;
                gNode.passThrough = activeGroup->isPassThrough();
                gNode.opacity = activeGroup->opacity();
                gNode.blendMode = activeGroup->blendMode();
                for (const auto& child : activeGroup->children()) {
                    if (!child || !child->isVisible() || child->opacity() <= 0.0f || child->type() != doc::LayerType::Raster) {
                        continue;
                    }
                    const auto* raster = static_cast<const doc::RasterLayer*>(child.get());
                    appendRasterLayer(
                        gNode,
                        raster,
                        activeGroup->offset(),
                        gNode.passThrough ? (gNode.opacity * child->opacity()) : child->opacity(),
                        child->blendMode());
                }
                if (!gNode.layers.empty()) {
                    snap.groups.push_back(std::move(gNode));
                }
            }
        }
        return snap;
    }

    for (const auto& group : document.groups()) {
        if (!group || !group->isVisible() || group->opacity() <= 0.0f) {
            continue;
        }
        ImageExportSnapshot::GroupSlice gNode;
        gNode.passThrough = group->isPassThrough();
        gNode.opacity = group->opacity();
        gNode.blendMode = group->blendMode();
        const QPoint groupOffset = group->offset();

        for (const auto& child : group->children()) {
            if (!child || !child->isVisible() || child->opacity() <= 0.0f || child->type() != doc::LayerType::Raster) {
                continue;
            }
            const auto* raster = static_cast<const doc::RasterLayer*>(child.get());
            appendRasterLayer(
                gNode,
                raster,
                groupOffset,
                gNode.passThrough ? (gNode.opacity * child->opacity()) : child->opacity(),
                child->blendMode());
        }

        if (!gNode.layers.empty()) {
            snap.groups.push_back(std::move(gNode));
        }
    }
    return snap;
}

QImage ImageExportService::renderPreviewThumbnail(
    const doc::Document& document,
    ExportRegionScope scope,
    bool applyPostEffects,
    int maxEdge)
{
    const QSize canvasSize = document.canvasSize();
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return {};
    }

    const int safeMax = std::clamp(maxEdge, 64, 640);
    const int longSide = std::max(canvasSize.width(), canvasSize.height());
    const double displayScale = (longSide > safeMax)
        ? (static_cast<double>(safeMax) / static_cast<double>(longSide))
        : 1.0;

    if (scope == ExportRegionScope::ActiveLayerOnly) {
        const ImageExportSnapshot snap = captureSnapshot(document, ExportRegionScope::ActiveLayerOnly);
        if (snap.groups.empty()) {
            return {};
        }
        const QSize thumbSize = canvasSize.scaled(safeMax, safeMax, Qt::KeepAspectRatio);
        QImage out(thumbSize, QImage::Format_RGBA8888_Premultiplied);
        out.fill(Qt::transparent);

        // 对大图使用低分辨率采样渲染，快速无卡顿
        const std::size_t mip = doc::DocumentProjection::chooseMipLevel(canvasSize, displayScale);
        if (auto activeLayer = document.activeLayer();
            activeLayer && activeLayer->type() == doc::LayerType::Raster && document.activeGroup()) {
            const auto* raster = static_cast<const doc::RasterLayer*>(activeLayer.get());
            const std::size_t useLvl = std::min(
                mip,
                raster->pyramid()->levelCount() > 0 ? raster->pyramid()->levelCount() - 1 : 0);
            const QSize lvlSize = doc::DocumentProjection::levelSizeForCanvas(canvasSize, useLvl);
            const double sc = 1.0 / static_cast<double>(1ULL << std::min<std::size_t>(useLvl, 16));
            auto dev = raster->pyramid()->deviceAtLevel(useLvl);
            if (dev) {
                QImage lvlImg(lvlSize, QImage::Format_RGBA8888_Premultiplied);
                lvlImg.fill(Qt::transparent);
                const QPoint rawOff = document.activeGroup()->offset() + raster->offset();
                const QPoint scaledOff(
                    static_cast<int>(std::lround(rawOff.x() * sc)),
                    static_cast<int>(std::lround(rawOff.y() * sc)));
                dev->readRect(QRect(QPoint(0, 0), lvlSize).translated(-scaledOff), lvlImg.bits(), static_cast<int>(lvlImg.bytesPerLine()));

                if (raster->opacity() < 0.9999f) {
                    const float op = std::clamp(raster->opacity(), 0.0f, 1.0f);
                    for (int y = 0; y < lvlImg.height(); ++y) {
                        std::uint8_t* p = lvlImg.scanLine(y);
                        for (int x = 0; x < lvlImg.width() * 4; ++x) {
                            p[x] = static_cast<std::uint8_t>(std::lround(p[x] * op));
                        }
                    }
                }
                if (applyPostEffects) {
                    if (document.hasActiveAutoColorPreview()) {
                        algo::applyAutoColorLutToRgba8Premul(
                            lvlImg.bits(), lvlImg.width(), lvlImg.height(), static_cast<int>(lvlImg.bytesPerLine()),
                            document.autoColorPreview().lut, document.autoColorPreview().strength01);
                    }
                    if (document.hasActiveColorGrading()) {
                        algo::applyColorGradingStackToRgba8Premul(
                            lvlImg.bits(), lvlImg.width(), lvlImg.height(), static_cast<int>(lvlImg.bytesPerLine()),
                            document.colorGradingStack());
                    }
                }
                return (lvlImg.width() > safeMax || lvlImg.height() > safeMax)
                    ? lvlImg.scaled(safeMax, safeMax, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                    : lvlImg;
            }
        }
        return out;
    }

    const std::size_t mip = doc::DocumentProjection::chooseMipLevel(canvasSize, displayScale);
    const QSize lvlSize = doc::DocumentProjection::levelSizeForCanvas(canvasSize, mip);
    const doc::CompositeBuffer comp = document.projection()->compositeLevelRegion(
        document,
        mip,
        QRect(QPoint(0, 0), lvlSize),
        applyPostEffects,
        /*exactColorGrading=*/false);
    if (comp.isEmpty()) {
        return {};
    }

    QImage img(
        comp.pixels.data(),
        comp.width(),
        comp.height(),
        comp.bytesPerLine(),
        QImage::Format_RGBA8888_Premultiplied);
    QImage copy = img.copy();

    if (scope == ExportRegionScope::SelectionBounds
        && document.selection()
        && !document.selection()->isEmpty()) {
        const QRect sel = document.selection()->bounds().intersected(QRect(QPoint(0, 0), canvasSize));
        if (!sel.isEmpty()) {
            const double sx = static_cast<double>(copy.width()) / static_cast<double>(canvasSize.width());
            const double sy = static_cast<double>(copy.height()) / static_cast<double>(canvasSize.height());
            const QRect cropRect(
                std::clamp(static_cast<int>(std::floor(sel.left() * sx)), 0, copy.width() - 1),
                std::clamp(static_cast<int>(std::floor(sel.top() * sy)), 0, copy.height() - 1),
                std::max(1, static_cast<int>(std::ceil(sel.width() * sx))),
                std::max(1, static_cast<int>(std::ceil(sel.height() * sy))));
            copy = copy.copy(cropRect.intersected(copy.rect()));
        }
    }

    if (copy.width() > safeMax || copy.height() > safeMax) {
        copy = copy.scaled(safeMax, safeMax, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return copy;
}

bool ImageExportService::exportSnapshot(
    const ImageExportSnapshot& snapshot,
    const QString& filePath,
    const ImageExportOptions& options,
    QString* errorOut,
    ImageExportStats* statsOut,
    const ExportProgressFn& onProgress,
    const std::atomic<bool>* cancelFlag)
{
    QElapsedTimer timer;
    timer.start();

    auto report = [&](int pct, const QString& text) {
        if (onProgress) {
            onProgress(std::clamp(pct, 0, 100), text);
        }
    };
    auto isCancelled = [&]() -> bool {
        return cancelFlag && cancelFlag->load(std::memory_order_acquire);
    };

    if (filePath.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("无效的导出文件路径。");
        }
        return false;
    }

    const QRect srcRect = snapshot.sourceRect;
    if (!srcRect.isValid() || srcRect.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("当前导出范围为空。");
        }
        return false;
    }

    const QSize targetSize = (options.outputSize.isValid() && !options.outputSize.isEmpty())
        ? options.outputSize
        : srcRect.size();
    const bool needsScale = (targetSize != srcRect.size());
    const bool wantAlpha = options.preserveAlpha && formatSupportsAlpha(options.format);
    const double effDpi = (options.dpi > 0.0) ? options.dpi : snapshot.documentDpi;

    // 路径 1：1:1 无缩放流式 TIFF 导出（1GB+ 大图零整图分配，峰值内存 < 32MB！）
    if (options.format == ExportImageFormat::Tiff && !needsScale) {
        report(2, QStringLiteral("正在流式合成并写入 TIFF 图像..."));
        TiffSaveOptions tiffOpts;
        tiffOpts.compression = options.tiffCompression;
        tiffOpts.preserveAlpha = wantAlpha;
        tiffOpts.bigTiffAuto = true;
        tiffOpts.forceBigTiff = options.tiffBigTiff;
        tiffOpts.dpi = effDpi;

        const int premulStride = srcRect.width() * 4;
        std::vector<std::uint8_t> premulBand(
            static_cast<std::size_t>(premulStride) * static_cast<std::size_t>(kStreamBandHeight));

        const bool ok = TiffCodec::saveStreamed(
            srcRect.width(),
            srcRect.height(),
            filePath,
            tiffOpts,
            [&](int yStart, int bandH, std::uint8_t* outPixels, int outStride) -> bool {
                if (isCancelled()) {
                    return false;
                }
                const std::size_t needed = static_cast<std::size_t>(premulStride) * static_cast<std::size_t>(bandH);
                if (premulBand.size() < needed) {
                    premulBand.resize(needed);
                }
                const QRect bandCanvasRect(srcRect.left(), srcRect.top() + yStart, srcRect.width(), bandH);
                renderSnapshotBandPremul(
                    snapshot,
                    bandCanvasRect,
                    options.applyPostEffects,
                    premulBand.data(),
                    premulStride);
                convertPremulBandToOutput(
                    premulBand.data(),
                    premulStride,
                    outPixels,
                    outStride,
                    srcRect.width(),
                    bandH,
                    wantAlpha,
                    options.matteColor);
                return true;
            },
            errorOut,
            [&](int pct) {
                report(pct, QStringLiteral("正在流式写入 TIFF 图像... (%1%)").arg(pct));
            },
            cancelFlag);

        if (!ok) {
            return false;
        }
        if (statsOut) {
            statsOut->exportedSize = targetSize;
            statsOut->fileBytes = static_cast<std::uint64_t>(QFileInfo(filePath).size());
            statsOut->usedStreaming = true;
            statsOut->elapsedMs = timer.elapsed();
        }
        return true;
    }

    // 路径 2：1:1 无缩放 PNG/JPEG/WebP/BMP（直接按带写入单份目标 QImage，省去整图二次副本）
    QImage finalOutImage;
    if (!needsScale) {
        finalOutImage = QImage(
            targetSize,
            wantAlpha ? QImage::Format_RGBA8888 : QImage::Format_RGB888);
        if (finalOutImage.isNull()) {
            if (errorOut) {
                *errorOut = QStringLiteral("图像分辨率过大，内存不足以分配单帧缓冲区（建议选择 TIFF 格式流式导出）。");
            }
            return false;
        }

        const int premulStride = srcRect.width() * 4;
        std::vector<std::uint8_t> premulBand(
            static_cast<std::size_t>(premulStride) * static_cast<std::size_t>(kStreamBandHeight));

        report(5, QStringLiteral("正在合成全分辨率图像..."));
        int lastPct = 5;
        for (int yOff = 0; yOff < srcRect.height(); yOff += kStreamBandHeight) {
            if (isCancelled()) {
                if (errorOut) {
                    *errorOut = QStringLiteral("导出已取消。");
                }
                return false;
            }
            const int curH = std::min(kStreamBandHeight, srcRect.height() - yOff);
            const QRect bandCanvasRect(srcRect.left(), srcRect.top() + yOff, srcRect.width(), curH);
            renderSnapshotBandPremul(
                snapshot,
                bandCanvasRect,
                options.applyPostEffects,
                premulBand.data(),
                premulStride);
            convertPremulBandToOutput(
                premulBand.data(),
                premulStride,
                finalOutImage.scanLine(yOff),
                static_cast<int>(finalOutImage.bytesPerLine()),
                srcRect.width(),
                curH,
                wantAlpha,
                options.matteColor);

            const int pct = 5 + static_cast<int>((static_cast<std::int64_t>(yOff + curH) * 65LL) / srcRect.height());
            if (pct != lastPct) {
                lastPct = pct;
                report(pct, QStringLiteral("正在合成全分辨率图像... (%1%)").arg(pct));
            }
        }
    } else {
        // 路径 3：带分辨率缩放导出（在预乘 Alpha 空间高质量缩放，杜绝半透明边缘黑边）
        QImage srcPremul(srcRect.size(), QImage::Format_RGBA8888_Premultiplied);
        if (srcPremul.isNull()) {
            if (errorOut) {
                *errorOut = QStringLiteral("源图像分辨率过大，内存不足以执行缩放导出。");
            }
            return false;
        }

        report(5, QStringLiteral("正在合成源分辨率图像..."));
        int lastPct = 5;
        for (int yOff = 0; yOff < srcRect.height(); yOff += kStreamBandHeight) {
            if (isCancelled()) {
                if (errorOut) {
                    *errorOut = QStringLiteral("导出已取消。");
                }
                return false;
            }
            const int curH = std::min(kStreamBandHeight, srcRect.height() - yOff);
            const QRect bandCanvasRect(srcRect.left(), srcRect.top() + yOff, srcRect.width(), curH);
            renderSnapshotBandPremul(
                snapshot,
                bandCanvasRect,
                options.applyPostEffects,
                srcPremul.scanLine(yOff),
                static_cast<int>(srcPremul.bytesPerLine()));

            const int pct = 5 + static_cast<int>((static_cast<std::int64_t>(yOff + curH) * 45LL) / srcRect.height());
            if (pct != lastPct) {
                lastPct = pct;
                report(pct, QStringLiteral("正在合成源分辨率图像... (%1%)").arg(pct));
            }
        }

        if (isCancelled()) {
            if (errorOut) {
                *errorOut = QStringLiteral("导出已取消。");
            }
            return false;
        }

        report(55, QStringLiteral("正在执行高质量重采样缩放..."));
        const QImage scaledPremul = srcPremul.scaled(
            targetSize,
            Qt::IgnoreAspectRatio,
            Qt::SmoothTransformation);
        srcPremul = QImage(); // 立即释放源图内存

        if (scaledPremul.isNull()) {
            if (errorOut) {
                *errorOut = QStringLiteral("目标分辨率缩放失败。");
            }
            return false;
        }

        if (options.format == ExportImageFormat::Tiff) {
            TiffSaveOptions tiffOpts;
            tiffOpts.compression = options.tiffCompression;
            tiffOpts.preserveAlpha = wantAlpha;
            tiffOpts.bigTiffAuto = true;
            tiffOpts.forceBigTiff = options.tiffBigTiff;
            tiffOpts.dpi = effDpi;

            const bool ok = TiffCodec::saveStreamed(
                scaledPremul.width(),
                scaledPremul.height(),
                filePath,
                tiffOpts,
                [&](int yStart, int bandH, std::uint8_t* outPixels, int outStride) -> bool {
                    if (isCancelled()) {
                        return false;
                    }
                    convertPremulBandToOutput(
                        scaledPremul.constScanLine(yStart),
                        static_cast<int>(scaledPremul.bytesPerLine()),
                        outPixels,
                        outStride,
                        scaledPremul.width(),
                        bandH,
                        wantAlpha,
                        options.matteColor);
                    return true;
                },
                errorOut,
                [&](int pct) {
                    const int mapped = 70 + (pct * 30) / 100;
                    report(mapped, QStringLiteral("正在写入缩放后的 TIFF 图像... (%1%)").arg(mapped));
                },
                cancelFlag);

            if (!ok) {
                return false;
            }
            if (statsOut) {
                statsOut->exportedSize = targetSize;
                statsOut->fileBytes = static_cast<std::uint64_t>(QFileInfo(filePath).size());
                statsOut->usedStreaming = false;
                statsOut->elapsedMs = timer.elapsed();
            }
            return true;
        }

        finalOutImage = QImage(
            scaledPremul.size(),
            wantAlpha ? QImage::Format_RGBA8888 : QImage::Format_RGB888);
        if (finalOutImage.isNull()) {
            if (errorOut) {
                *errorOut = QStringLiteral("内存不足以分配目标图像缓冲区。");
            }
            return false;
        }
        convertPremulBandToOutput(
            scaledPremul.constBits(),
            static_cast<int>(scaledPremul.bytesPerLine()),
            finalOutImage.bits(),
            static_cast<int>(finalOutImage.bytesPerLine()),
            scaledPremul.width(),
            scaledPremul.height(),
            wantAlpha,
            options.matteColor);
    }

    if (isCancelled()) {
        if (errorOut) {
            *errorOut = QStringLiteral("导出已取消。");
        }
        return false;
    }

    applyDpiToImage(finalOutImage, effDpi);
    report(78, QStringLiteral("正在编码并原子写入 %1 文件...").arg(defaultExtension(options.format).toUpper()));

    if (!writeNonTiffAtomic(finalOutImage, filePath, options, errorOut)) {
        return false;
    }

    report(100, QStringLiteral("导出完成"));
    if (statsOut) {
        statsOut->exportedSize = targetSize;
        statsOut->fileBytes = static_cast<std::uint64_t>(QFileInfo(filePath).size());
        statsOut->usedStreaming = false;
        statsOut->elapsedMs = timer.elapsed();
    }
    return true;
}

bool ImageExportService::exportDocument(
    const doc::Document& document,
    const QString& filePath,
    const ImageExportOptions& options,
    QString* errorOut,
    ImageExportStats* statsOut,
    const ExportProgressFn& onProgress,
    const std::atomic<bool>* cancelFlag)
{
    const ImageExportSnapshot snap = captureSnapshot(document, options.scope);
    return exportSnapshot(snap, filePath, options, errorOut, statsOut, onProgress, cancelFlag);
}

} // namespace yh::io
