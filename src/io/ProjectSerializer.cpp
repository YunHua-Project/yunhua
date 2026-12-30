#include "io/ProjectSerializer.h"

#include "io/FastTileCodec.h"
#include "io/ProjectFormatV2.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <random>
#include <thread>
#include <unordered_map>

#ifdef Q_OS_WIN
#include <io.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace yh::io {

namespace {

using namespace format_v2;

constexpr std::size_t kWriteBufferBytes = 4U * 1024U * 1024U; // 4 MiB 顺序写缓冲，最大化 SSD 吞吐
constexpr std::size_t kTileBatchSize = 512U;                  // 每批 512 块 (~8 MiB)，控制峰值内存 < 16 MiB
constexpr std::uint64_t kAutoCompactMinFileBytes = 4ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kMaxSafeBlobBytes = 256ULL * 1024ULL * 1024ULL;

// 驻留在 Document::m_storageIndex 中的工程磁盘索引（用于 Ctrl+S 毫秒级增量追加保存）
struct SavedProjectIndex {
    QString canonicalFilePath;
    std::uint64_t sessionUuidLo = 0;
    std::uint64_t sessionUuidHi = 0;
    std::uint64_t generation = 0;
    std::uint64_t appendOffset = 0;
    // 本会话内已落盘且仍有效的 tileContentId -> 磁盘 Blob 描述（支持编辑/撤销后均零重压缩复用）
    std::unordered_map<std::uint64_t, BlobIndexEntryV2> savedTilesByContentId;
};

QString normalizeCanonicalPath(const QString& filePath)
{
    QFileInfo fi(filePath);
    QString canon = fi.canonicalFilePath();
    if (canon.isEmpty()) {
        canon = QDir::cleanPath(fi.absoluteFilePath());
    }
#ifdef Q_OS_WIN
    return canon.toLower();
#else
    return canon;
#endif
}

void generateSessionUuid(std::uint64_t& lo, std::uint64_t& hi)
{
    const QUuid u = QUuid::createUuid();
    const QByteArray bytes = u.toRfc4122();
    if (bytes.size() == 16) {
        lo = getU64(reinterpret_cast<const std::uint8_t*>(bytes.constData()));
        hi = getU64(reinterpret_cast<const std::uint8_t*>(bytes.constData() + 8));
        return;
    }
    std::random_device rd;
    lo = (static_cast<std::uint64_t>(rd()) << 32U) ^ rd();
    hi = (static_cast<std::uint64_t>(rd()) << 32U) ^ rd();
}

void flushOsFileHandle(QFile& file)
{
    file.flush();
#ifdef Q_OS_WIN
    const int fd = file.handle();
    if (fd >= 0) {
        const auto h = reinterpret_cast<HANDLE>(_get_osfhandle(fd));
        if (h && h != INVALID_HANDLE_VALUE) {
            FlushFileBuffers(h);
        }
    }
#endif
}

class BufferedWriter {
public:
    BufferedWriter(QIODevice& dev, std::uint64_t startOffset)
        : m_dev(dev)
        , m_offset(startOffset)
    {
        m_buf.reserve(kWriteBufferBytes);
    }

    std::uint64_t currentOffset() const noexcept { return m_offset; }

    bool write(const void* data, std::size_t size)
    {
        if (size == 0) {
            return true;
        }
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        if (size >= kWriteBufferBytes) {
            if (!flush()) {
                return false;
            }
            if (!writeAll(bytes, size)) {
                return false;
            }
            m_offset += size;
            return true;
        }
        if (m_buf.size() + size > kWriteBufferBytes) {
            if (!flush()) {
                return false;
            }
        }
        m_buf.insert(m_buf.end(), bytes, bytes + size);
        m_offset += size;
        return true;
    }

    bool flush()
    {
        if (m_buf.empty()) {
            return true;
        }
        const bool ok = writeAll(m_buf.data(), m_buf.size());
        m_buf.clear();
        return ok;
    }

private:
    bool writeAll(const std::uint8_t* ptr, std::size_t size)
    {
        std::size_t remaining = size;
        while (remaining > 0) {
            const qint64 written = m_dev.write(
                reinterpret_cast<const char*>(ptr),
                static_cast<qint64>(remaining));
            if (written <= 0) {
                return false;
            }
            ptr += static_cast<std::size_t>(written);
            remaining -= static_cast<std::size_t>(written);
        }
        return true;
    }

    QIODevice& m_dev;
    std::uint64_t m_offset = 0;
    std::vector<std::uint8_t> m_buf;
};

bool readExactAt(QFile& file, std::uint64_t offset, std::uint8_t* dst, std::size_t size)
{
    if (size == 0) {
        return true;
    }
    if (!file.seek(static_cast<qint64>(offset))) {
        return false;
    }
    std::size_t got = 0;
    while (got < size) {
        const qint64 n = file.read(
            reinterpret_cast<char*>(dst + got),
            static_cast<qint64>(size - got));
        if (n <= 0) {
            return false;
        }
        got += static_cast<std::size_t>(n);
    }
    return true;
}

// === 非破坏性调色栈 JSON 序列化与反序列化 ===
QJsonObject serializeColorGradingStack(const algo::ColorGradingStack& stack)
{
    QJsonObject obj;
    obj[QStringLiteral("previewEnabled")] = stack.previewEnabled;
    QJsonArray layersArr;
    for (const auto& l : stack.layers) {
        QJsonObject lo;
        lo[QStringLiteral("id")] = l.id;
        lo[QStringLiteral("name")] = l.name;
        lo[QStringLiteral("type")] = static_cast<int>(l.type);
        lo[QStringLiteral("enabled")] = l.enabled;
        lo[QStringLiteral("opacity")] = l.opacity;

        switch (l.type) {
        case algo::ColorGradingLayerType::BrightnessContrast: {
            QJsonObject bc;
            bc[QStringLiteral("brightness")] = l.brightnessContrast.brightness;
            bc[QStringLiteral("contrast")] = l.brightnessContrast.contrast;
            bc[QStringLiteral("useLegacy")] = l.brightnessContrast.useLegacy;
            lo[QStringLiteral("brightnessContrast")] = bc;
            break;
        }
        case algo::ColorGradingLayerType::Curves: {
            QJsonArray chArr;
            for (const auto& pts : l.curves.channels) {
                QJsonArray pArr;
                for (const auto& pt : pts) {
                    QJsonArray xy;
                    xy.append(pt.x);
                    xy.append(pt.y);
                    pArr.append(xy);
                }
                chArr.append(pArr);
            }
            lo[QStringLiteral("curves")] = chArr;
            break;
        }
        case algo::ColorGradingLayerType::HueSaturation: {
            QJsonArray chArr;
            for (const auto& cv : l.hueSaturation.channels) {
                QJsonObject co;
                co[QStringLiteral("hue")] = cv.hue;
                co[QStringLiteral("saturation")] = cv.saturation;
                co[QStringLiteral("lightness")] = cv.lightness;
                co[QStringLiteral("hasCustomRange")] = cv.hasCustomRange;
                if (cv.hasCustomRange) {
                    QJsonArray r;
                    r.append(cv.range.outerLeft);
                    r.append(cv.range.innerLeft);
                    r.append(cv.range.innerRight);
                    r.append(cv.range.outerRight);
                    co[QStringLiteral("range")] = r;
                }
                chArr.append(co);
            }
            lo[QStringLiteral("hueSaturation")] = chArr;
            break;
        }
        case algo::ColorGradingLayerType::SelectiveColor: {
            QJsonObject sc;
            sc[QStringLiteral("absolute")] = l.selectiveColor.absolute;
            QJsonArray chArr;
            for (const auto& cv : l.selectiveColor.channels) {
                QJsonArray cmyk;
                cmyk.append(cv.cyan);
                cmyk.append(cv.magenta);
                cmyk.append(cv.yellow);
                cmyk.append(cv.black);
                chArr.append(cmyk);
            }
            sc[QStringLiteral("channels")] = chArr;
            lo[QStringLiteral("selectiveColor")] = sc;
            break;
        }
        }
        layersArr.append(lo);
    }
    obj[QStringLiteral("layers")] = layersArr;
    return obj;
}

algo::ColorGradingStack deserializeColorGradingStack(const QJsonObject& obj)
{
    algo::ColorGradingStack stack;
    stack.previewEnabled = obj[QStringLiteral("previewEnabled")].toBool(true);
    const QJsonArray layersArr = obj[QStringLiteral("layers")].toArray();
    for (const QJsonValue& val : layersArr) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject lo = val.toObject();
        algo::ColorGradingLayer l;
        l.id = lo[QStringLiteral("id")].toString();
        if (l.id.isEmpty()) {
            l.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        l.name = lo[QStringLiteral("name")].toString();
        const int typeInt = std::clamp(lo[QStringLiteral("type")].toInt(0), 0, 3);
        l.type = static_cast<algo::ColorGradingLayerType>(typeInt);
        l.enabled = lo[QStringLiteral("enabled")].toBool(true);
        l.opacity = std::clamp(lo[QStringLiteral("opacity")].toInt(100), 0, 100);

        switch (l.type) {
        case algo::ColorGradingLayerType::BrightnessContrast: {
            const QJsonObject bc = lo[QStringLiteral("brightnessContrast")].toObject();
            l.brightnessContrast.brightness = std::clamp(bc[QStringLiteral("brightness")].toInt(0), -150, 150);
            l.brightnessContrast.contrast = std::clamp(bc[QStringLiteral("contrast")].toInt(0), -50, 100);
            l.brightnessContrast.useLegacy = bc[QStringLiteral("useLegacy")].toBool(false);
            break;
        }
        case algo::ColorGradingLayerType::Curves: {
            const QJsonArray chArr = lo[QStringLiteral("curves")].toArray();
            for (int c = 0; c < 4 && c < chArr.size(); ++c) {
                const QJsonArray pArr = chArr[c].toArray();
                std::vector<algo::CurvePoint> pts;
                pts.reserve(static_cast<std::size_t>(pArr.size()));
                for (const QJsonValue& pv : pArr) {
                    const QJsonArray xy = pv.toArray();
                    if (xy.size() >= 2) {
                        pts.push_back(algo::CurvePoint{
                            std::clamp(xy[0].toInt(0), 0, 255),
                            std::clamp(xy[1].toInt(0), 0, 255),
                        });
                    }
                }
                if (pts.size() >= 2) {
                    l.curves.channels[static_cast<std::size_t>(c)] = std::move(pts);
                }
            }
            break;
        }
        case algo::ColorGradingLayerType::HueSaturation: {
            const QJsonArray chArr = lo[QStringLiteral("hueSaturation")].toArray();
            for (int c = 0; c < 7 && c < chArr.size(); ++c) {
                const QJsonObject co = chArr[c].toObject();
                auto& cv = l.hueSaturation.channels[static_cast<std::size_t>(c)];
                cv.hue = std::clamp(co[QStringLiteral("hue")].toInt(0), -180, 180);
                cv.saturation = std::clamp(co[QStringLiteral("saturation")].toInt(0), -100, 100);
                cv.lightness = std::clamp(co[QStringLiteral("lightness")].toInt(0), -100, 100);
                cv.hasCustomRange = co[QStringLiteral("hasCustomRange")].toBool(false);
                if (cv.hasCustomRange) {
                    const QJsonArray r = co[QStringLiteral("range")].toArray();
                    if (r.size() >= 4) {
                        cv.range = algo::HueRange{
                            r[0].toInt(315), r[1].toInt(345), r[2].toInt(15), r[3].toInt(45)
                        };
                    }
                }
            }
            break;
        }
        case algo::ColorGradingLayerType::SelectiveColor: {
            const QJsonObject sc = lo[QStringLiteral("selectiveColor")].toObject();
            l.selectiveColor.absolute = sc[QStringLiteral("absolute")].toBool(false);
            const QJsonArray chArr = sc[QStringLiteral("channels")].toArray();
            for (int c = 0; c < 9 && c < chArr.size(); ++c) {
                const QJsonArray cmyk = chArr[c].toArray();
                if (cmyk.size() >= 4) {
                    auto& cv = l.selectiveColor.channels[static_cast<std::size_t>(c)];
                    cv.cyan = std::clamp(cmyk[0].toInt(0), -100, 100);
                    cv.magenta = std::clamp(cmyk[1].toInt(0), -100, 100);
                    cv.yellow = std::clamp(cmyk[2].toInt(0), -100, 100);
                    cv.black = std::clamp(cmyk[3].toInt(0), -100, 100);
                }
            }
            break;
        }
        }
        stack.layers.push_back(std::move(l));
    }
    return stack;
}

// 写入普通二进制辅助块（TileMap / AutoColor 3D LUT / Preview 缩略图），自动尝试 LZ4 压缩并记录 CRC32
bool appendAuxBlob(
    BufferedWriter& writer,
    std::vector<BlobIndexEntryV2>& blobTable,
    BlobKind kind,
    const std::uint8_t* rawData,
    std::size_t rawSize,
    std::uint32_t& outBlobIndex)
{
    std::vector<std::uint8_t> comp;
    const bool usedLz4 = compressBufferLz4(rawData, rawSize, comp);
    const std::uint8_t* payloadPtr = usedLz4 ? comp.data() : rawData;
    const std::size_t payloadSize = usedLz4 ? comp.size() : rawSize;

    BlobIndexEntryV2 entry;
    entry.offset = writer.currentOffset();
    entry.compressedSize = static_cast<std::uint32_t>(payloadSize);
    entry.uncompressedSize = static_cast<std::uint32_t>(rawSize);
    entry.payloadCrc32 = crc32Ieee(payloadPtr, payloadSize);
    entry.blobKind = static_cast<std::uint8_t>(kind);
    entry.codec = static_cast<std::uint8_t>(usedLz4 ? TileCodec::Lz4Raw : TileCodec::Raw);
    entry.flags = kTileFlagNone;
    entry.contentHash64 = hash64Content(rawData, rawSize);

    if (!writer.write(payloadPtr, payloadSize)) {
        return false;
    }
    outBlobIndex = static_cast<std::uint32_t>(blobTable.size());
    blobTable.push_back(entry);
    return true;
}

bool readAndDecodeAuxBlob(
    QFile& file,
    std::uint64_t fileSize,
    const BlobIndexEntryV2& entry,
    std::vector<std::uint8_t>& outRaw,
    QString* errorOut)
{
    if (entry.compressedSize == 0 || entry.uncompressedSize == 0
        || entry.compressedSize > kMaxSafeBlobBytes
        || entry.uncompressedSize > kMaxSafeBlobBytes
        || entry.offset > fileSize
        || entry.compressedSize > fileSize - entry.offset) {
        if (errorOut) {
            *errorOut = QStringLiteral("工程辅助数据块边界损坏。");
        }
        return false;
    }

    std::vector<std::uint8_t> comp(entry.compressedSize);
    if (!readExactAt(file, entry.offset, comp.data(), comp.size())) {
        if (errorOut) {
            *errorOut = QStringLiteral("读取工程辅助数据块失败。");
        }
        return false;
    }
    if (crc32Ieee(comp.data(), comp.size()) != entry.payloadCrc32) {
        if (errorOut) {
            *errorOut = QStringLiteral("工程辅助数据块 CRC32 校验失败（文件可能损坏）。");
        }
        return false;
    }

    const auto codec = static_cast<TileCodec>(entry.codec);
    if (codec == TileCodec::Raw) {
        if (comp.size() != entry.uncompressedSize) {
            if (errorOut) {
                *errorOut = QStringLiteral("工程辅助数据块长度不匹配。");
            }
            return false;
        }
        outRaw = std::move(comp);
        return true;
    }
    if (codec == TileCodec::Lz4Raw) {
        outRaw.resize(entry.uncompressedSize);
        if (!lz4DecompressBlock(comp.data(), comp.size(), outRaw.data(), outRaw.size())) {
            if (errorOut) {
                *errorOut = QStringLiteral("工程辅助数据块 LZ4 解压失败。");
            }
            return false;
        }
        return true;
    }
    if (errorOut) {
        *errorOut = QStringLiteral("未知的工程辅助数据块编码格式。");
    }
    return false;
}

} // namespace

QString ProjectSerializer::projectFileFilter()
{
    return QStringLiteral("云画工程文件 (*.yhproj)");
}

DocumentSaveSnapshot ProjectSerializer::captureSnapshot(const doc::Document& document)
{
    DocumentSaveSnapshot snap;
    snap.canvasSize = document.canvasSize();
    snap.dpi = document.dpi();
    snap.activeGroupId = document.activeGroupId();
    snap.activeLayerId = document.activeLayerId();
    snap.groupCounter = document.groupCounter();
    snap.layerCounter = document.layerCounter();
    snap.autoColorPreview = document.autoColorPreview();
    snap.colorGradingStack = document.colorGradingStack();
    snap.previousStorageIndex = document.storageIndex();

    snap.groups.reserve(document.groups().size());
    for (const auto& group : document.groups()) {
        if (!group) {
            continue;
        }
        DocumentSaveSnapshot::GroupSnap gs;
        gs.id = group->id();
        gs.name = group->name();
        gs.visible = group->isVisible();
        gs.locked = group->isLocked();
        gs.opacity = group->opacity();
        gs.blendMode = group->blendMode();
        gs.offset = group->offset();
        gs.passThrough = group->isPassThrough();

        gs.children.reserve(group->children().size());
        for (const auto& child : group->children()) {
            if (!child) {
                continue;
            }
            DocumentSaveSnapshot::ChildSnap cs;
            cs.type = child->type();
            if (child->type() == doc::LayerType::Raster) {
                const auto* raster = static_cast<const doc::RasterLayer*>(child.get());
                cs.raster.id = raster->id();
                cs.raster.name = raster->name();
                cs.raster.visible = raster->isVisible();
                cs.raster.locked = raster->isLocked();
                cs.raster.opacity = raster->opacity();
                cs.raster.blendMode = raster->blendMode();
                cs.raster.offset = raster->offset();
                auto baseDev = raster->paintDeviceForRead();
                cs.raster.pixelFormat = baseDev ? baseDev->format() : core::PixelFormat::Rgba8Premul;
                cs.raster.baseSize = raster->pyramid()->baseSize().isValid()
                    ? raster->pyramid()->baseSize()
                    : document.canvasSize();
                // O(1) COW 浅拷贝：仅复制 tile shared_ptr 哈希表，零像素拷贝！
                cs.raster.level0Device = baseDev ? baseDev->cloneShallow() : nullptr;
                gs.children.push_back(std::move(cs));
            } else if (child->type() == doc::LayerType::Adjustment) {
                const auto* adj = static_cast<const doc::AdjustmentLayer*>(child.get());
                cs.adjustment.id = adj->id();
                cs.adjustment.name = adj->name();
                cs.adjustment.visible = adj->isVisible();
                cs.adjustment.locked = adj->isLocked();
                cs.adjustment.opacity = adj->opacity();
                cs.adjustment.blendMode = adj->blendMode();
                cs.adjustment.offset = adj->offset();
                cs.adjustment.params = adj->params();
                gs.children.push_back(std::move(cs));
            }
        }
        snap.groups.push_back(std::move(gs));
    }

    if (document.selection() && !document.selection()->isEmpty() && document.selection()->alphaDevice()) {
        snap.hasSelection = true;
        snap.selectionBounds = document.selection()->bounds();
        snap.selectionMask = document.selection()->alphaDevice()->cloneShallow();
    }

    if (document.hasOriginalImage() && document.originalPyramid() && document.originalPyramid()->baseDeviceForRead()) {
        snap.originalImageSize = document.originalImageSize();
        snap.originalImageDevice = document.originalPyramid()->baseDeviceForRead()->cloneShallow();
    }

    // 毫秒级从 Mipmap 缩略层级生成 <= 512px 内嵌合成预览图（类 Photoshop PSD 预览）
    if (snap.canvasSize.isValid() && !snap.canvasSize.isEmpty() && document.hasVisibleContent()) {
        const int longest = std::max(snap.canvasSize.width(), snap.canvasSize.height());
        const double previewScale = (longest > 512) ? (512.0 / static_cast<double>(longest)) : 1.0;
        std::size_t previewMip = doc::DocumentProjection::chooseMipLevel(snap.canvasSize, previewScale);
        for (const auto& group : document.groups()) {
            if (!group || !group->isVisible()) {
                continue;
            }
            for (const auto& child : group->children()) {
                if (child && child->isVisible() && child->type() == doc::LayerType::Raster && child->hasVisualContent()) {
                    const auto* raster = static_cast<const doc::RasterLayer*>(child.get());
                    const std::size_t maxLvl = raster->pyramid()->levelCount() > 0
                        ? raster->pyramid()->levelCount() - 1
                        : 0;
                    previewMip = std::min(previewMip, maxLvl);
                }
            }
        }
        const QSize lvlSz = doc::DocumentProjection::levelSizeForCanvas(snap.canvasSize, previewMip);
        const doc::CompositeBuffer comp = document.projection()->compositeLevelRegion(
            document, previewMip, QRect(QPoint(0, 0), lvlSz), /*applyPostEffects=*/true, /*exactColorGrading=*/false);
        if (!comp.isEmpty()) {
            QImage rawImg(
                comp.pixels.data(),
                comp.width(),
                comp.height(),
                comp.bytesPerLine(),
                QImage::Format_RGBA8888_Premultiplied);
            QImage scaled = (std::max(rawImg.width(), rawImg.height()) > 512)
                ? rawImg.scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                : rawImg.copy();
            scaled = scaled.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
            snap.previewSize = scaled.size();
            const std::size_t rowBytes = static_cast<std::size_t>(scaled.width()) * 4U;
            snap.previewRgba8Premul.resize(rowBytes * static_cast<std::size_t>(scaled.height()));
            for (int y = 0; y < scaled.height(); ++y) {
                std::memcpy(
                    snap.previewRgba8Premul.data() + static_cast<std::size_t>(y) * rowBytes,
                    scaled.constScanLine(y),
                    rowBytes);
            }
        }
    }

    return snap;
}

bool ProjectSerializer::saveSnapshot(
    const DocumentSaveSnapshot& snapshot,
    const QString& filePath,
    SaveMode mode,
    QString* errorOut,
    ProjectSaveStats* statsOut,
    std::shared_ptr<const void>* updatedIndexOut,
    const ProjectProgressFn& onProgress)
{
    QElapsedTimer timer;
    timer.start();

    if (filePath.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("保存路径不能为空。");
        }
        return false;
    }

    auto reportProgress = [&](int pct, const QString& text) {
        if (onProgress) {
            onProgress(std::clamp(pct, 0, 100), text);
        }
    };
    reportProgress(2, QStringLiteral("正在索引分块与去重..."));

    // 1. 收集所有需要持久化的像素分块，按 Tile::contentId() 执行跨图层 COW 零冗余去重
    struct UniqueTileRef {
        std::shared_ptr<const core::Tile> tile;
        std::uint32_t blobIndex = 0;
        bool reusedFromDisk = false;
        BlobIndexEntryV2 reusedEntry{};
    };

    struct LayerTileMapPlan {
        std::vector<TileMapRecordV2> records;
    };

    std::vector<UniqueTileRef> uniqueTiles;
    std::unordered_map<std::uint64_t, std::uint32_t> contentIdToBlobIndex;
    std::uint64_t totalTileRefs = 0;
    std::uint64_t rawPixelBytes = 0;

    auto registerDevice = [&](const std::shared_ptr<const core::PaintDevice>& dev,
                              LayerTileMapPlan& outPlan,
                              bool countInLayerTileStats = true) {
        if (!dev || dev->allocatedTileCount() == 0) {
            return;
        }
        outPlan.records.reserve(dev->allocatedTileCount());
        dev->forEachTile([&](core::TileCoord coord, const std::shared_ptr<core::Tile>& tile) {
            if (countInLayerTileStats) {
                ++totalTileRefs;
            }
            const std::uint64_t cid = tile->contentId();
            auto it = contentIdToBlobIndex.find(cid);
            std::uint32_t bIdx = 0;
            if (it != contentIdToBlobIndex.end()) {
                bIdx = it->second;
            } else {
                bIdx = static_cast<std::uint32_t>(uniqueTiles.size());
                contentIdToBlobIndex.emplace(cid, bIdx);
                UniqueTileRef ref;
                ref.tile = tile;
                ref.blobIndex = bIdx;
                rawPixelBytes += tile->byteSize();
                uniqueTiles.push_back(std::move(ref));
            }
            outPlan.records.push_back(TileMapRecordV2{coord.x, coord.y, bIdx});
        });
        std::sort(outPlan.records.begin(), outPlan.records.end(), [](const TileMapRecordV2& a, const TileMapRecordV2& b) {
            return (a.ty != b.ty) ? (a.ty < b.ty) : (a.tx < b.tx);
        });
    };

    // 按组/子层索引收集每个栅格层的分块表
    std::vector<std::vector<LayerTileMapPlan>> layerTilePlans(snapshot.groups.size());
    for (std::size_t gi = 0; gi < snapshot.groups.size(); ++gi) {
        const auto& g = snapshot.groups[gi];
        layerTilePlans[gi].resize(g.children.size());
        for (std::size_t li = 0; li < g.children.size(); ++li) {
            if (g.children[li].type == doc::LayerType::Raster) {
                registerDevice(g.children[li].raster.level0Device, layerTilePlans[gi][li]);
            }
        }
    }

    LayerTileMapPlan selectionTilePlan;
    if (snapshot.hasSelection && snapshot.selectionMask) {
        registerDevice(snapshot.selectionMask, selectionTilePlan);
    }

    LayerTileMapPlan originalImageTilePlan;
    if (snapshot.originalImageSize.isValid() && !snapshot.originalImageSize.isEmpty() && snapshot.originalImageDevice) {
        registerDevice(snapshot.originalImageDevice, originalImageTilePlan, /*countInLayerTileStats=*/false);
    }

    // 2. 判断是否满足「毫秒级增量追加提交」条件（SaveMode::Auto + 磁盘文件会话/代际完全吻合 + 死区比例受控）
    const auto prevIdx = std::static_pointer_cast<const SavedProjectIndex>(snapshot.previousStorageIndex);
    const QString targetCanon = normalizeCanonicalPath(filePath);
    bool useIncremental = false;
    std::uint64_t reusedBytesEst = 0;
    std::uint64_t reusedTileCount = 0;

    if (mode == SaveMode::Auto
        && prevIdx
        && prevIdx->canonicalFilePath == targetCanon
        && prevIdx->appendOffset >= kHeaderBytes
        && QFileInfo::exists(filePath)) {
        // 核验磁盘文件当前 64 字节文件头，防止文件被外部进程替换或截断
        QFile checkFile(filePath);
        if (checkFile.open(QIODevice::ReadOnly)) {
            const std::uint64_t onDiskSize = static_cast<std::uint64_t>(checkFile.size());
            std::array<std::uint8_t, kHeaderBytes> hdrBuf{};
            FileHeaderV2 diskHdr{};
            if (onDiskSize >= prevIdx->appendOffset
                && readExactAt(checkFile, 0, hdrBuf.data(), kHeaderBytes)
                && deserializeHeader(hdrBuf.data(), kHeaderBytes, diskHdr)
                && diskHdr.sessionUuidLo == prevIdx->sessionUuidLo
                && diskHdr.sessionUuidHi == prevIdx->sessionUuidHi
                && diskHdr.generation == prevIdx->generation) {
                for (auto& ref : uniqueTiles) {
                    const auto it = prevIdx->savedTilesByContentId.find(ref.tile->contentId());
                    if (it != prevIdx->savedTilesByContentId.end()
                        && it->second.offset >= kHeaderBytes
                        && it->second.offset + it->second.compressedSize <= prevIdx->appendOffset) {
                        ref.reusedFromDisk = true;
                        ref.reusedEntry = it->second;
                        reusedBytesEst += it->second.compressedSize;
                        ++reusedTileCount;
                    }
                }

                // 若没有任何块可复用且旧文件不小，直接紧凑全量写入更省空间；否则计算死区占比 (< 35%)
                const std::uint64_t dirtyTiles = uniqueTiles.size() - reusedTileCount;
                const std::uint64_t estNewTileBytes = dirtyTiles * 8192ULL;
                const std::uint64_t estLiveBytes = reusedBytesEst + estNewTileBytes;
                const std::uint64_t estTotalAfter = prevIdx->appendOffset + estNewTileBytes;
                const bool withinDeadBudget = (estTotalAfter <= kAutoCompactMinFileBytes)
                    || (estLiveBytes * 100ULL >= estTotalAfter * 65ULL);

                if (reusedTileCount > 0 && withinDeadBudget) {
                    useIncremental = true;
                } else {
                    for (auto& ref : uniqueTiles) {
                        ref.reusedFromDisk = false;
                    }
                    reusedTileCount = 0;
                }
            }
        }
    }

    // 3. 收集本次需要编码并写入磁盘的脏分块索引列表
    std::vector<std::size_t> dirtyTileIndices;
    dirtyTileIndices.reserve(uniqueTiles.size() - static_cast<std::size_t>(reusedTileCount));
    for (std::size_t i = 0; i < uniqueTiles.size(); ++i) {
        if (!uniqueTiles[i].reusedFromDisk) {
            dirtyTileIndices.push_back(i);
        }
    }

    // 4. 准备最终 BlobIndexTable（前 uniqueTiles.size() 项与像素分块 1:1 对应，随后追加 TileMap / LUT / Preview）
    std::vector<BlobIndexEntryV2> blobTable(uniqueTiles.size());
    for (std::size_t i = 0; i < uniqueTiles.size(); ++i) {
        if (uniqueTiles[i].reusedFromDisk) {
            blobTable[i] = uniqueTiles[i].reusedEntry;
        }
    }

    // 准备新的会话索引（供后续 Ctrl+S 复用）
    auto nextIndex = std::make_shared<SavedProjectIndex>();
    if (useIncremental) {
        nextIndex->sessionUuidLo = prevIdx->sessionUuidLo;
        nextIndex->sessionUuidHi = prevIdx->sessionUuidHi;
        nextIndex->generation = prevIdx->generation + 1U;
        // 保留本会话历史仍然位于磁盘中的有效块映射，即使 Undo 回退后 Ctrl+S 依然零重压缩复用！
        nextIndex->savedTilesByContentId = prevIdx->savedTilesByContentId;
    } else {
        generateSessionUuid(nextIndex->sessionUuidLo, nextIndex->sessionUuidHi);
        nextIndex->generation = 1U;
        nextIndex->savedTilesByContentId.reserve(uniqueTiles.size());
    }

    // 5. 封装核心流水线写入逻辑（同时服务 FullCompact 的 QSaveFile 与 Incremental 的 QFile 追加）
    std::uint64_t finalFooterOffset = 0;
    std::uint64_t finalFileSize = 0;
    std::uint32_t previewBlobIdx = 0xFFFFFFFFU;

    auto writeAllBlobsAndCommitMetadata = [&](BufferedWriter& writer) -> bool {
        // 5.1 流水线分批多线程编码脏像素分块并顺序写入磁盘（每批 512 块，峰值内存极低）
        const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
        const std::size_t totalDirty = dirtyTileIndices.size();
        std::vector<EncodedTileBlob> batchEncoded;

        for (std::size_t batchBegin = 0; batchBegin < totalDirty; batchBegin += kTileBatchSize) {
            const std::size_t batchEnd = std::min(totalDirty, batchBegin + kTileBatchSize);
            const std::size_t count = batchEnd - batchBegin;
            batchEncoded.resize(count);

            auto encodeRange = [&](std::size_t localB, std::size_t localE) {
                for (std::size_t k = localB; k < localE; ++k) {
                    const std::size_t uIdx = dirtyTileIndices[batchBegin + k];
                    batchEncoded[k] = encodeTilePayload(*uniqueTiles[uIdx].tile);
                }
            };

            if (count >= 16U && hwThreads > 1U) {
                const std::size_t workers = std::min<std::size_t>(hwThreads, (count + 7U) / 8U);
                const std::size_t chunk = (count + workers - 1U) / workers;
                std::vector<std::thread> pool;
                pool.reserve(workers);
                for (std::size_t w = 0; w < workers; ++w) {
                    const std::size_t b = w * chunk;
                    const std::size_t e = std::min(count, b + chunk);
                    if (b < e) {
                        pool.emplace_back(encodeRange, b, e);
                    }
                }
                for (auto& th : pool) {
                    th.join();
                }
            } else {
                encodeRange(0, count);
            }

            for (std::size_t k = 0; k < count; ++k) {
                const std::size_t uIdx = dirtyTileIndices[batchBegin + k];
                const EncodedTileBlob& enc = batchEncoded[k];
                const core::Tile& tile = *uniqueTiles[uIdx].tile;

                BlobIndexEntryV2 entry;
                entry.offset = writer.currentOffset();
                entry.compressedSize = static_cast<std::uint32_t>(enc.payload.size());
                entry.uncompressedSize = enc.uncompressedSize;
                entry.payloadCrc32 = enc.payloadCrc32;
                entry.blobKind = static_cast<std::uint8_t>(
                    tile.format() == core::PixelFormat::Alpha8 ? BlobKind::TileAlpha8 : BlobKind::TileRgba8Premul);
                entry.codec = static_cast<std::uint8_t>(enc.codec);
                entry.flags = enc.flags;
                entry.contentHash64 = enc.contentHash64;

                if (!writer.write(enc.payload.data(), enc.payload.size())) {
                    return false;
                }
                blobTable[uIdx] = entry;
                nextIndex->savedTilesByContentId[tile.contentId()] = entry;
            }

            const int pct = 8 + static_cast<int>((static_cast<double>(batchEnd) / static_cast<double>(std::max<std::size_t>(1, totalDirty))) * 76.0);
            reportProgress(pct, QStringLiteral("正在高速压缩写入分块 (%1 / %2)...").arg(batchEnd).arg(totalDirty));
        }

        reportProgress(88, QStringLiteral("正在写入图层元数据与索引表..."));

        // 5.2 写入各栅格层二进制 TileMap 块并构建 JSON Manifest
        QJsonObject manifest;
        manifest[QStringLiteral("format")] = QStringLiteral("yhproj");
        manifest[QStringLiteral("version")] = 2;
        manifest[QStringLiteral("width")] = snapshot.canvasSize.width();
        manifest[QStringLiteral("height")] = snapshot.canvasSize.height();
        manifest[QStringLiteral("dpi")] = snapshot.dpi;
        manifest[QStringLiteral("activeGroupId")] = snapshot.activeGroupId.toString(QUuid::WithoutBraces);
        manifest[QStringLiteral("activeLayerId")] = snapshot.activeLayerId.toString(QUuid::WithoutBraces);
        manifest[QStringLiteral("groupCounter")] = snapshot.groupCounter;
        manifest[QStringLiteral("layerCounter")] = snapshot.layerCounter;

        auto writeTileMapBlob = [&](const LayerTileMapPlan& plan, std::uint32_t& outIdx) -> bool {
            if (plan.records.empty()) {
                outIdx = 0xFFFFFFFFU;
                return true;
            }
            std::vector<std::uint8_t> packed(plan.records.size() * kTileMapRecordBytes);
            for (std::size_t i = 0; i < plan.records.size(); ++i) {
                serializeTileMapRecord(plan.records[i], packed.data() + i * kTileMapRecordBytes);
            }
            return appendAuxBlob(writer, blobTable, BlobKind::TileMap, packed.data(), packed.size(), outIdx);
        };

        QJsonArray groupsArr;
        for (std::size_t gi = 0; gi < snapshot.groups.size(); ++gi) {
            const auto& g = snapshot.groups[gi];
            QJsonObject gObj;
            gObj[QStringLiteral("id")] = g.id.toString(QUuid::WithoutBraces);
            gObj[QStringLiteral("name")] = g.name;
            gObj[QStringLiteral("visible")] = g.visible;
            gObj[QStringLiteral("locked")] = g.locked;
            gObj[QStringLiteral("opacity")] = static_cast<double>(g.opacity);
            gObj[QStringLiteral("blendMode")] = static_cast<int>(g.blendMode);
            gObj[QStringLiteral("offsetX")] = g.offset.x();
            gObj[QStringLiteral("offsetY")] = g.offset.y();
            gObj[QStringLiteral("passThrough")] = g.passThrough;

            QJsonArray childrenArr;
            for (std::size_t li = 0; li < g.children.size(); ++li) {
                const auto& child = g.children[li];
                QJsonObject cObj;
                if (child.type == doc::LayerType::Raster) {
                    std::uint32_t mapBlobIdx = 0xFFFFFFFFU;
                    if (!writeTileMapBlob(layerTilePlans[gi][li], mapBlobIdx)) {
                        return false;
                    }
                    cObj[QStringLiteral("type")] = QStringLiteral("raster");
                    cObj[QStringLiteral("id")] = child.raster.id.toString(QUuid::WithoutBraces);
                    cObj[QStringLiteral("name")] = child.raster.name;
                    cObj[QStringLiteral("visible")] = child.raster.visible;
                    cObj[QStringLiteral("locked")] = child.raster.locked;
                    cObj[QStringLiteral("opacity")] = static_cast<double>(child.raster.opacity);
                    cObj[QStringLiteral("blendMode")] = static_cast<int>(child.raster.blendMode);
                    cObj[QStringLiteral("offsetX")] = child.raster.offset.x();
                    cObj[QStringLiteral("offsetY")] = child.raster.offset.y();
                    cObj[QStringLiteral("pixelFormat")] = static_cast<int>(child.raster.pixelFormat);
                    cObj[QStringLiteral("baseWidth")] = child.raster.baseSize.width();
                    cObj[QStringLiteral("baseHeight")] = child.raster.baseSize.height();
                    cObj[QStringLiteral("tileCount")] = static_cast<qint64>(layerTilePlans[gi][li].records.size());
                    if (mapBlobIdx != 0xFFFFFFFFU) {
                        cObj[QStringLiteral("tileMapBlobIndex")] = static_cast<qint64>(mapBlobIdx);
                    }
                } else if (child.type == doc::LayerType::Adjustment) {
                    cObj[QStringLiteral("type")] = QStringLiteral("adjustment");
                    cObj[QStringLiteral("id")] = child.adjustment.id.toString(QUuid::WithoutBraces);
                    cObj[QStringLiteral("name")] = child.adjustment.name;
                    cObj[QStringLiteral("visible")] = child.adjustment.visible;
                    cObj[QStringLiteral("locked")] = child.adjustment.locked;
                    cObj[QStringLiteral("opacity")] = static_cast<double>(child.adjustment.opacity);
                    cObj[QStringLiteral("blendMode")] = static_cast<int>(child.adjustment.blendMode);
                    cObj[QStringLiteral("offsetX")] = child.adjustment.offset.x();
                    cObj[QStringLiteral("offsetY")] = child.adjustment.offset.y();
                    cObj[QStringLiteral("exposure")] = static_cast<double>(child.adjustment.params.exposure);
                    cObj[QStringLiteral("contrast")] = static_cast<double>(child.adjustment.params.contrast);
                    cObj[QStringLiteral("temperature")] = static_cast<double>(child.adjustment.params.temperature);
                    cObj[QStringLiteral("tint")] = static_cast<double>(child.adjustment.params.tint);
                    cObj[QStringLiteral("saturation")] = static_cast<double>(child.adjustment.params.saturation);
                    cObj[QStringLiteral("lightness")] = static_cast<double>(child.adjustment.params.lightness);
                }
                childrenArr.append(cObj);
            }
            gObj[QStringLiteral("children")] = childrenArr;
            groupsArr.append(gObj);
        }
        manifest[QStringLiteral("groups")] = groupsArr;

        // 5.3 选区蒙版元数据与分块映射
        if (snapshot.hasSelection && !selectionTilePlan.records.empty()) {
            std::uint32_t selMapIdx = 0xFFFFFFFFU;
            if (!writeTileMapBlob(selectionTilePlan, selMapIdx)) {
                return false;
            }
            QJsonObject selObj;
            selObj[QStringLiteral("x")] = snapshot.selectionBounds.x();
            selObj[QStringLiteral("y")] = snapshot.selectionBounds.y();
            selObj[QStringLiteral("w")] = snapshot.selectionBounds.width();
            selObj[QStringLiteral("h")] = snapshot.selectionBounds.height();
            selObj[QStringLiteral("tileCount")] = static_cast<qint64>(selectionTilePlan.records.size());
            selObj[QStringLiteral("tileMapBlobIndex")] = static_cast<qint64>(selMapIdx);
            manifest[QStringLiteral("selection")] = selObj;
        }

        // 5.3b 不可变原图对照快照元数据与分块映射
        if (snapshot.originalImageSize.isValid() && !snapshot.originalImageSize.isEmpty() && !originalImageTilePlan.records.empty()) {
            std::uint32_t origMapIdx = 0xFFFFFFFFU;
            if (!writeTileMapBlob(originalImageTilePlan, origMapIdx)) {
                return false;
            }
            QJsonObject origObj;
            origObj[QStringLiteral("width")] = snapshot.originalImageSize.width();
            origObj[QStringLiteral("height")] = snapshot.originalImageSize.height();
            origObj[QStringLiteral("tileCount")] = static_cast<qint64>(originalImageTilePlan.records.size());
            origObj[QStringLiteral("tileMapBlobIndex")] = static_cast<qint64>(origMapIdx);
            manifest[QStringLiteral("originalImage")] = origObj;
        }

        // 5.4 24 色卡自动校色非破坏性 3D LUT 预览状态
        if (snapshot.autoColorPreview.lut.isValid()) {
            const auto& lutData = snapshot.autoColorPreview.lut.lutRgbData;
            std::uint32_t lutBlobIdx = 0xFFFFFFFFU;
            if (!appendAuxBlob(
                    writer,
                    blobTable,
                    BlobKind::AutoColorLut3D,
                    reinterpret_cast<const std::uint8_t*>(lutData.data()),
                    lutData.size() * sizeof(float),
                    lutBlobIdx)) {
                return false;
            }
            QJsonObject autoObj;
            autoObj[QStringLiteral("enabled")] = snapshot.autoColorPreview.enabled;
            autoObj[QStringLiteral("strength01")] = static_cast<double>(snapshot.autoColorPreview.strength01);
            autoObj[QStringLiteral("lutBlobIndex")] = static_cast<qint64>(lutBlobIdx);
            manifest[QStringLiteral("autoColorPreview")] = autoObj;
        }

        // 5.5 非破坏性手动调色栈（亮度/对比度、曲线、色相/饱和度、可选颜色）
        manifest[QStringLiteral("colorGradingStack")] = serializeColorGradingStack(snapshot.colorGradingStack);

        // 5.6 内嵌 <= 512px 合成预览图（供秒级预览）
        if (snapshot.previewSize.isValid() && !snapshot.previewSize.isEmpty() && !snapshot.previewRgba8Premul.empty()) {
            std::vector<std::uint8_t> previewPacked(8U + snapshot.previewRgba8Premul.size());
            putU32(previewPacked.data() + 0, static_cast<std::uint32_t>(snapshot.previewSize.width()));
            putU32(previewPacked.data() + 4, static_cast<std::uint32_t>(snapshot.previewSize.height()));
            std::memcpy(previewPacked.data() + 8, snapshot.previewRgba8Premul.data(), snapshot.previewRgba8Premul.size());
            if (!appendAuxBlob(
                    writer,
                    blobTable,
                    BlobKind::PreviewRgba8,
                    previewPacked.data(),
                    previewPacked.size(),
                    previewBlobIdx)) {
                return false;
            }
        }

        // 5.7 计算当前活跃载荷总字节数并写出 LZ4 压缩的 BlobIndexTable
        std::uint64_t liveBytes = 0;
        std::vector<std::uint8_t> rawBlobTable(blobTable.size() * kBlobEntryBytes);
        for (std::size_t i = 0; i < blobTable.size(); ++i) {
            liveBytes += blobTable[i].compressedSize;
            serializeBlobEntry(blobTable[i], rawBlobTable.data() + i * kBlobEntryBytes);
        }

        const std::uint64_t blobTableOffset = writer.currentOffset();
        std::uint32_t blobTableStoredSize = 0;
        if (!rawBlobTable.empty()) {
            std::vector<std::uint8_t> compTable;
            if (compressBufferLz4(rawBlobTable.data(), rawBlobTable.size(), compTable)) {
                blobTableStoredSize = static_cast<std::uint32_t>(compTable.size());
                if (!writer.write(compTable.data(), compTable.size())) {
                    return false;
                }
            } else {
                // 极小表无法压缩时直接以 rawSize 标记（解包时若 compSize == rawSize 则按未压缩读取）
                blobTableStoredSize = static_cast<std::uint32_t>(rawBlobTable.size());
                if (!writer.write(rawBlobTable.data(), rawBlobTable.size())) {
                    return false;
                }
            }
        }

        // 5.8 写出 LZ4 压缩的 Manifest JSON
        const QByteArray manifestRaw = QJsonDocument(manifest).toJson(QJsonDocument::Compact);
        const std::uint64_t manifestOffset = writer.currentOffset();
        std::uint32_t manifestStoredSize = 0;
        {
            std::vector<std::uint8_t> compManifest;
            if (compressBufferLz4(
                    reinterpret_cast<const std::uint8_t*>(manifestRaw.constData()),
                    static_cast<std::size_t>(manifestRaw.size()),
                    compManifest)) {
                manifestStoredSize = static_cast<std::uint32_t>(compManifest.size());
                if (!writer.write(compManifest.data(), compManifest.size())) {
                    return false;
                }
            } else {
                manifestStoredSize = static_cast<std::uint32_t>(manifestRaw.size());
                if (!writer.write(manifestRaw.constData(), static_cast<std::size_t>(manifestRaw.size()))) {
                    return false;
                }
            }
        }

        // 5.9 写出 64 字节不可变提交尾 (CommitFooterV2)
        CommitFooterV2 footer;
        footer.generation = nextIndex->generation;
        footer.blobTableOffset = blobTableOffset;
        footer.blobTableCompSize = blobTableStoredSize;
        footer.blobCount = static_cast<std::uint32_t>(blobTable.size());
        footer.manifestOffset = manifestOffset;
        footer.manifestCompSize = manifestStoredSize;
        footer.manifestRawSize = static_cast<std::uint32_t>(manifestRaw.size());
        footer.livePayloadBytes = liveBytes;
        footer.previewBlobIndex = previewBlobIdx;

        finalFooterOffset = writer.currentOffset();
        const auto footerBytes = serializeFooter(footer);
        if (!writer.write(footerBytes.data(), footerBytes.size())) {
            return false;
        }
        if (!writer.flush()) {
            return false;
        }
        finalFileSize = writer.currentOffset();
        return true;
    };

    // 6. 执行实际落盘：增量追加提交 OR 紧凑全量原子写入
    if (useIncremental) {
        QFile file(filePath);
        if (!file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
            if (errorOut) {
                *errorOut = file.errorString();
            }
            return false;
        }
        // 清理可能残留的未提交尾字节，从上次已提交尾之后安全追加
        if (static_cast<std::uint64_t>(file.size()) > prevIdx->appendOffset) {
            file.resize(static_cast<qint64>(prevIdx->appendOffset));
        }
        if (!file.seek(static_cast<qint64>(prevIdx->appendOffset))) {
            if (errorOut) {
                *errorOut = file.errorString();
            }
            return false;
        }

        BufferedWriter writer(file, prevIdx->appendOffset);
        if (!writeAllBlobsAndCommitMetadata(writer)) {
            if (errorOut) {
                *errorOut = file.errorString();
            }
            return false;
        }

        // 先将新增数据与新 Footer 刷盘，再原子翻转 64 字节文件头指向新 Footer（断电安全！）
        flushOsFileHandle(file);

        FileHeaderV2 newHdr;
        newHdr.headerFlags = (previewBlobIdx != 0xFFFFFFFFU) ? kHeaderFlagHasPreview : kHeaderFlagNone;
        newHdr.activeFooterOffset = finalFooterOffset;
        newHdr.activeFooterSize = kFooterBytes;
        newHdr.generation = nextIndex->generation;
        newHdr.sessionUuidLo = nextIndex->sessionUuidLo;
        newHdr.sessionUuidHi = nextIndex->sessionUuidHi;
        const auto hdrBytes = serializeHeader(newHdr);

        if (!file.seek(0)
            || file.write(reinterpret_cast<const char*>(hdrBytes.data()), static_cast<qint64>(hdrBytes.size())) != static_cast<qint64>(hdrBytes.size())) {
            if (errorOut) {
                *errorOut = file.errorString();
            }
            return false;
        }
        flushOsFileHandle(file);
        file.close();
    } else {
        QSaveFile saveFile(filePath);
        if (!saveFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (errorOut) {
                *errorOut = saveFile.errorString();
            }
            return false;
        }

        // 占位 64 字节文件头
        const std::array<std::uint8_t, kHeaderBytes> placeholder{};
        if (saveFile.write(reinterpret_cast<const char*>(placeholder.data()), static_cast<qint64>(placeholder.size())) != static_cast<qint64>(placeholder.size())) {
            if (errorOut) {
                *errorOut = saveFile.errorString();
            }
            saveFile.cancelWriting();
            return false;
        }

        BufferedWriter writer(saveFile, kHeaderBytes);
        if (!writeAllBlobsAndCommitMetadata(writer)) {
            if (errorOut) {
                *errorOut = saveFile.errorString();
            }
            saveFile.cancelWriting();
            return false;
        }

        FileHeaderV2 finalHdr;
        finalHdr.headerFlags = kHeaderFlagCompacted | ((previewBlobIdx != 0xFFFFFFFFU) ? kHeaderFlagHasPreview : kHeaderFlagNone);
        finalHdr.activeFooterOffset = finalFooterOffset;
        finalHdr.activeFooterSize = kFooterBytes;
        finalHdr.generation = nextIndex->generation;
        finalHdr.sessionUuidLo = nextIndex->sessionUuidLo;
        finalHdr.sessionUuidHi = nextIndex->sessionUuidHi;
        const auto hdrBytes = serializeHeader(finalHdr);

        if (!saveFile.seek(0)
            || saveFile.write(reinterpret_cast<const char*>(hdrBytes.data()), static_cast<qint64>(hdrBytes.size())) != static_cast<qint64>(hdrBytes.size())) {
            if (errorOut) {
                *errorOut = saveFile.errorString();
            }
            saveFile.cancelWriting();
            return false;
        }
        if (!saveFile.commit()) {
            if (errorOut) {
                *errorOut = saveFile.errorString();
            }
            return false;
        }
    }

    nextIndex->canonicalFilePath = normalizeCanonicalPath(filePath);
    nextIndex->appendOffset = finalFileSize;
    if (updatedIndexOut) {
        *updatedIndexOut = std::move(nextIndex);
    }

    if (statsOut) {
        statsOut->incremental = useIncremental;
        statsOut->totalTiles = totalTileRefs;
        statsOut->uniqueBlobs = uniqueTiles.size();
        statsOut->reusedBlobs = reusedTileCount;
        statsOut->writtenBlobs = dirtyTileIndices.size();
        statsOut->rawPixelBytes = rawPixelBytes;
        statsOut->fileBytes = finalFileSize;
        statsOut->elapsedMs = timer.elapsed();
    }

    reportProgress(100, QStringLiteral("保存完成"));
    return true;
}

bool ProjectSerializer::saveProject(
    doc::Document& document,
    const QString& filePath,
    QString* errorOut,
    SaveMode mode,
    ProjectSaveStats* statsOut,
    const ProjectProgressFn& onProgress)
{
    const DocumentSaveSnapshot snap = captureSnapshot(document);
    std::shared_ptr<const void> updatedIndex;
    if (!saveSnapshot(snap, filePath, mode, errorOut, statsOut, &updatedIndex, onProgress)) {
        return false;
    }
    document.setStorageIndex(std::move(updatedIndex));
    return true;
}

bool ProjectSerializer::saveProject(
    const doc::Document& document,
    const QString& filePath,
    QString* errorOut,
    SaveMode mode,
    ProjectSaveStats* statsOut,
    const ProjectProgressFn& onProgress)
{
    const DocumentSaveSnapshot snap = captureSnapshot(document);
    return saveSnapshot(snap, filePath, mode, errorOut, statsOut, nullptr, onProgress);
}

bool ProjectSerializer::loadProjectToState(
    const QString& filePath,
    doc::RestoredProjectState& outState,
    QString* errorOut,
    const ProjectProgressFn& onProgress)
{
    auto reportProgress = [&](int pct, const QString& text) {
        if (onProgress) {
            onProgress(std::clamp(pct, 0, 100), text);
        }
    };

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorOut) {
            *errorOut = file.errorString();
        }
        return false;
    }

    const std::uint64_t fileSize = static_cast<std::uint64_t>(file.size());
    if (fileSize < kHeaderBytes + kFooterBytes) {
        if (errorOut) {
            *errorOut = QStringLiteral("工程文件不完整或格式无效。");
        }
        return false;
    }

    reportProgress(5, QStringLiteral("正在校验工程文件头与索引表..."));

    std::array<std::uint8_t, kHeaderBytes> hdrBuf{};
    FileHeaderV2 hdr{};
    if (!readExactAt(file, 0, hdrBuf.data(), kHeaderBytes)
        || !deserializeHeader(hdrBuf.data(), kHeaderBytes, hdr)) {
        if (errorOut) {
            *errorOut = QStringLiteral("工程文件头校验失败（非有效的 .yhproj 工程文件或文件已损坏）。");
        }
        return false;
    }

    if (hdr.activeFooterOffset < kHeaderBytes
        || hdr.activeFooterOffset + kFooterBytes > fileSize) {
        if (errorOut) {
            *errorOut = QStringLiteral("工程提交尾偏移越界。");
        }
        return false;
    }

    std::array<std::uint8_t, kFooterBytes> ftrBuf{};
    CommitFooterV2 footer{};
    if (!readExactAt(file, hdr.activeFooterOffset, ftrBuf.data(), kFooterBytes)
        || !deserializeFooter(ftrBuf.data(), kFooterBytes, footer)
        || footer.generation != hdr.generation) {
        if (errorOut) {
            *errorOut = QStringLiteral("工程提交尾 CRC32 校验失败或代际不匹配。");
        }
        return false;
    }

    // 读取并解包 BlobIndexTable
    std::vector<BlobIndexEntryV2> blobTable;
    if (footer.blobCount > 0) {
        const std::size_t rawTableBytes = static_cast<std::size_t>(footer.blobCount) * kBlobEntryBytes;
        if (footer.blobTableCompSize == 0
            || footer.blobTableOffset + footer.blobTableCompSize > fileSize
            || rawTableBytes > kMaxSafeBlobBytes) {
            if (errorOut) {
                *errorOut = QStringLiteral("工程分块索引表损坏。");
            }
            return false;
        }
        std::vector<std::uint8_t> rawTable;
        if (footer.blobTableCompSize == rawTableBytes) {
            rawTable.resize(rawTableBytes);
            if (!readExactAt(file, footer.blobTableOffset, rawTable.data(), rawTableBytes)) {
                if (errorOut) {
                    *errorOut = QStringLiteral("读取工程分块索引表失败。");
                }
                return false;
            }
        } else {
            std::vector<std::uint8_t> compTable(footer.blobTableCompSize);
            if (!readExactAt(file, footer.blobTableOffset, compTable.data(), compTable.size())) {
                if (errorOut) {
                    *errorOut = QStringLiteral("读取压缩分块索引表失败。");
                }
                return false;
            }
            rawTable.resize(rawTableBytes);
            if (!lz4DecompressBlock(compTable.data(), compTable.size(), rawTable.data(), rawTable.size())) {
                if (errorOut) {
                    *errorOut = QStringLiteral("解压工程分块索引表失败。");
                }
                return false;
            }
        }
        blobTable.resize(footer.blobCount);
        for (std::uint32_t i = 0; i < footer.blobCount; ++i) {
            blobTable[i] = deserializeBlobEntry(rawTable.data() + static_cast<std::size_t>(i) * kBlobEntryBytes);
        }
    }

    // 读取并解包 Manifest JSON
    if (footer.manifestRawSize == 0
        || footer.manifestCompSize == 0
        || footer.manifestOffset + footer.manifestCompSize > fileSize
        || footer.manifestRawSize > kMaxSafeBlobBytes) {
        if (errorOut) {
            *errorOut = QStringLiteral("工程清单元数据区损坏。");
        }
        return false;
    }

    QByteArray manifestBytes(static_cast<qsizetype>(footer.manifestRawSize), Qt::Uninitialized);
    if (footer.manifestCompSize == footer.manifestRawSize) {
        if (!readExactAt(
                file,
                footer.manifestOffset,
                reinterpret_cast<std::uint8_t*>(manifestBytes.data()),
                footer.manifestRawSize)) {
            if (errorOut) {
                *errorOut = QStringLiteral("读取工程清单失败。");
            }
            return false;
        }
    } else {
        std::vector<std::uint8_t> compManifest(footer.manifestCompSize);
        if (!readExactAt(file, footer.manifestOffset, compManifest.data(), compManifest.size())) {
            if (errorOut) {
                *errorOut = QStringLiteral("读取压缩工程清单失败。");
            }
            return false;
        }
        if (!lz4DecompressBlock(
                compManifest.data(),
                compManifest.size(),
                reinterpret_cast<std::uint8_t*>(manifestBytes.data()),
                footer.manifestRawSize)) {
            if (errorOut) {
                *errorOut = QStringLiteral("解压工程清单失败。");
            }
            return false;
        }
    }

    QJsonParseError parseError{};
    const QJsonDocument jsonDoc = QJsonDocument::fromJson(manifestBytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !jsonDoc.isObject()) {
        if (errorOut) {
            *errorOut = QStringLiteral("工程清单 JSON 解析失败：%1").arg(parseError.errorString());
        }
        return false;
    }
    const QJsonObject manifest = jsonDoc.object();

    outState = doc::RestoredProjectState{};
    outState.canvasSize = QSize(
        std::max(1, manifest[QStringLiteral("width")].toInt(1600)),
        std::max(1, manifest[QStringLiteral("height")].toInt(1200)));
    outState.dpi = manifest[QStringLiteral("dpi")].toDouble(300.0);
    outState.filePath = filePath;
    outState.activeGroupId = QUuid::fromString(manifest[QStringLiteral("activeGroupId")].toString());
    outState.activeLayerId = QUuid::fromString(manifest[QStringLiteral("activeLayerId")].toString());
    outState.groupCounter = manifest[QStringLiteral("groupCounter")].toInt(0);
    outState.layerCounter = manifest[QStringLiteral("layerCounter")].toInt(0);

    // 解析各图层和选区的 TileMap 辅助块，并收集所有需要解码的唯一像素 BlobIndex
    struct PendingLayerTiles {
        std::shared_ptr<core::PaintDevice> device;
        std::shared_ptr<doc::RasterLayer> rasterLayer;
        QSize baseSize;
        std::vector<TileMapRecordV2> records;
    };

    std::vector<PendingLayerTiles> pendingLayers;
    std::vector<std::uint8_t> blobReferenced(blobTable.size(), 0);

    auto readTileMapRecords = [&](std::uint32_t mapBlobIdx, std::vector<TileMapRecordV2>& outRecs) -> bool {
        if (mapBlobIdx >= blobTable.size()) {
            if (errorOut) {
                *errorOut = QStringLiteral("图层分块映射索引越界。");
            }
            return false;
        }
        std::vector<std::uint8_t> rawMap;
        if (!readAndDecodeAuxBlob(file, fileSize, blobTable[mapBlobIdx], rawMap, errorOut)) {
            return false;
        }
        if (rawMap.size() % kTileMapRecordBytes != 0) {
            if (errorOut) {
                *errorOut = QStringLiteral("图层分块映射表长度异常。");
            }
            return false;
        }
        const std::size_t n = rawMap.size() / kTileMapRecordBytes;
        outRecs.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            outRecs[i] = deserializeTileMapRecord(rawMap.data() + i * kTileMapRecordBytes);
            if (outRecs[i].blobIndex >= blobTable.size()) {
                if (errorOut) {
                    *errorOut = QStringLiteral("像素分块索引越界。");
                }
                return false;
            }
            blobReferenced[outRecs[i].blobIndex] = 1;
        }
        return true;
    };

    const QJsonArray groupsArr = manifest[QStringLiteral("groups")].toArray();
    outState.groups.reserve(static_cast<std::size_t>(groupsArr.size()));
    for (const QJsonValue& gv : groupsArr) {
        const QJsonObject gObj = gv.toObject();
        auto group = std::make_shared<doc::GroupLayer>(gObj[QStringLiteral("name")].toString(QStringLiteral("组 1")));
        group->setId(QUuid::fromString(gObj[QStringLiteral("id")].toString()));
        group->setVisible(gObj[QStringLiteral("visible")].toBool(true));
        group->setLocked(gObj[QStringLiteral("locked")].toBool(false));
        group->setOpacity(static_cast<float>(std::clamp(gObj[QStringLiteral("opacity")].toDouble(1.0), 0.0, 1.0)));
        group->setBlendMode(static_cast<algo::BlendMode>(gObj[QStringLiteral("blendMode")].toInt(0)));
        group->setOffset(QPoint(gObj[QStringLiteral("offsetX")].toInt(0), gObj[QStringLiteral("offsetY")].toInt(0)));
        group->setPassThrough(gObj[QStringLiteral("passThrough")].toBool(true));

        const QJsonArray childrenArr = gObj[QStringLiteral("children")].toArray();
        for (const QJsonValue& cv : childrenArr) {
            const QJsonObject cObj = cv.toObject();
            const QString typeStr = cObj[QStringLiteral("type")].toString(QStringLiteral("raster"));
            if (typeStr == QStringLiteral("adjustment")) {
                algo::ColorCorrectionParams params;
                params.exposure = static_cast<float>(cObj[QStringLiteral("exposure")].toDouble(0.0));
                params.contrast = static_cast<float>(cObj[QStringLiteral("contrast")].toDouble(0.0));
                params.temperature = static_cast<float>(cObj[QStringLiteral("temperature")].toDouble(0.0));
                params.tint = static_cast<float>(cObj[QStringLiteral("tint")].toDouble(0.0));
                params.saturation = static_cast<float>(cObj[QStringLiteral("saturation")].toDouble(0.0));
                params.lightness = static_cast<float>(cObj[QStringLiteral("lightness")].toDouble(0.0));
                auto adj = std::make_shared<doc::AdjustmentLayer>(cObj[QStringLiteral("name")].toString(), params);
                adj->setId(QUuid::fromString(cObj[QStringLiteral("id")].toString()));
                adj->setVisible(cObj[QStringLiteral("visible")].toBool(true));
                adj->setLocked(cObj[QStringLiteral("locked")].toBool(false));
                adj->setOpacity(static_cast<float>(std::clamp(cObj[QStringLiteral("opacity")].toDouble(1.0), 0.0, 1.0)));
                adj->setBlendMode(static_cast<algo::BlendMode>(cObj[QStringLiteral("blendMode")].toInt(0)));
                adj->setOffset(QPoint(cObj[QStringLiteral("offsetX")].toInt(0), cObj[QStringLiteral("offsetY")].toInt(0)));
                group->addChild(std::move(adj));
            } else {
                const auto fmt = (cObj[QStringLiteral("pixelFormat")].toInt(0) == static_cast<int>(core::PixelFormat::Alpha8))
                    ? core::PixelFormat::Alpha8
                    : core::PixelFormat::Rgba8Premul;
                auto dev = std::make_shared<core::PaintDevice>(fmt);
                auto raster = std::make_shared<doc::RasterLayer>(
                    cObj[QStringLiteral("name")].toString(QStringLiteral("图层")),
                    dev,
                    QSize());
                raster->setId(QUuid::fromString(cObj[QStringLiteral("id")].toString()));
                raster->setVisible(cObj[QStringLiteral("visible")].toBool(true));
                raster->setLocked(cObj[QStringLiteral("locked")].toBool(false));
                raster->setOpacity(static_cast<float>(std::clamp(cObj[QStringLiteral("opacity")].toDouble(1.0), 0.0, 1.0)));
                raster->setBlendMode(static_cast<algo::BlendMode>(cObj[QStringLiteral("blendMode")].toInt(0)));
                raster->setOffset(QPoint(cObj[QStringLiteral("offsetX")].toInt(0), cObj[QStringLiteral("offsetY")].toInt(0)));

                const QSize baseSz(
                    std::max(1, cObj[QStringLiteral("baseWidth")].toInt(outState.canvasSize.width())),
                    std::max(1, cObj[QStringLiteral("baseHeight")].toInt(outState.canvasSize.height())));

                if (cObj.contains(QStringLiteral("tileMapBlobIndex"))) {
                    PendingLayerTiles pending;
                    pending.device = dev;
                    pending.rasterLayer = raster;
                    pending.baseSize = baseSz;
                    const std::uint32_t mapIdx = static_cast<std::uint32_t>(cObj[QStringLiteral("tileMapBlobIndex")].toInteger(-1));
                    if (!readTileMapRecords(mapIdx, pending.records)) {
                        return false;
                    }
                    pendingLayers.push_back(std::move(pending));
                }
                group->addChild(std::move(raster));
            }
        }
        outState.groups.push_back(std::move(group));
    }

    // 选区蒙版
    std::vector<TileMapRecordV2> selectionRecords;
    if (manifest.contains(QStringLiteral("selection"))) {
        const QJsonObject selObj = manifest[QStringLiteral("selection")].toObject();
        outState.selectionBounds = QRect(
            selObj[QStringLiteral("x")].toInt(0),
            selObj[QStringLiteral("y")].toInt(0),
            selObj[QStringLiteral("w")].toInt(0),
            selObj[QStringLiteral("h")].toInt(0));
        if (selObj.contains(QStringLiteral("tileMapBlobIndex")) && !outState.selectionBounds.isEmpty()) {
            const std::uint32_t mapIdx = static_cast<std::uint32_t>(selObj[QStringLiteral("tileMapBlobIndex")].toInteger(-1));
            if (!readTileMapRecords(mapIdx, selectionRecords)) {
                return false;
            }
            outState.selectionMask = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
        }
    }

    // 不可变原图对照快照
    std::vector<TileMapRecordV2> originalImageRecords;
    std::shared_ptr<core::PaintDevice> originalImageDev;
    if (manifest.contains(QStringLiteral("originalImage"))) {
        const QJsonObject origObj = manifest[QStringLiteral("originalImage")].toObject();
        const QSize origSz(
            std::max(0, origObj[QStringLiteral("width")].toInt(0)),
            std::max(0, origObj[QStringLiteral("height")].toInt(0)));
        if (origObj.contains(QStringLiteral("tileMapBlobIndex")) && origSz.isValid() && !origSz.isEmpty()) {
            const std::uint32_t mapIdx = static_cast<std::uint32_t>(origObj[QStringLiteral("tileMapBlobIndex")].toInteger(-1));
            if (!readTileMapRecords(mapIdx, originalImageRecords)) {
                return false;
            }
            outState.originalImageSize = origSz;
            originalImageDev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
        }
    }

    // 自动校色 3D LUT 预览状态
    if (manifest.contains(QStringLiteral("autoColorPreview"))) {
        const QJsonObject autoObj = manifest[QStringLiteral("autoColorPreview")].toObject();
        const std::uint32_t lutIdx = static_cast<std::uint32_t>(autoObj[QStringLiteral("lutBlobIndex")].toInteger(-1));
        if (lutIdx < blobTable.size()) {
            std::vector<std::uint8_t> rawLut;
            if (!readAndDecodeAuxBlob(file, fileSize, blobTable[lutIdx], rawLut, errorOut)) {
                return false;
            }
            if (rawLut.size() == algo::AutoColorLut3D::kExpectedFloatCount * sizeof(float)) {
                outState.autoColorPreview.lut.lutRgbData.resize(algo::AutoColorLut3D::kExpectedFloatCount);
                std::memcpy(outState.autoColorPreview.lut.lutRgbData.data(), rawLut.data(), rawLut.size());
                outState.autoColorPreview.enabled = autoObj[QStringLiteral("enabled")].toBool(false);
                outState.autoColorPreview.strength01 = static_cast<float>(
                    std::clamp(autoObj[QStringLiteral("strength01")].toDouble(1.0), 0.0, 1.0));
            }
        }
    }

    // 非破坏性手动调色栈
    if (manifest.contains(QStringLiteral("colorGradingStack"))) {
        outState.colorGradingStack = deserializeColorGradingStack(manifest[QStringLiteral("colorGradingStack")].toObject());
    }

    // 按磁盘偏移升序排列所有被引用的唯一像素分块 -> 严格顺序读盘 + 分批多线程并行解码！
    std::vector<std::uint32_t> uniqueBlobIds;
    uniqueBlobIds.reserve(blobTable.size());
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(blobTable.size()); ++i) {
        if (blobReferenced[i]) {
            uniqueBlobIds.push_back(i);
        }
    }
    std::sort(uniqueBlobIds.begin(), uniqueBlobIds.end(), [&](std::uint32_t a, std::uint32_t b) {
        return blobTable[a].offset < blobTable[b].offset;
    });

    std::vector<std::shared_ptr<core::Tile>> decodedTiles(blobTable.size());
    auto loadedIndex = std::make_shared<SavedProjectIndex>();
    loadedIndex->canonicalFilePath = normalizeCanonicalPath(filePath);
    loadedIndex->sessionUuidLo = hdr.sessionUuidLo;
    loadedIndex->sessionUuidHi = hdr.sessionUuidHi;
    loadedIndex->generation = hdr.generation;
    loadedIndex->appendOffset = hdr.activeFooterOffset + kFooterBytes;
    loadedIndex->savedTilesByContentId.reserve(uniqueBlobIds.size());

    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    const std::size_t totalUnique = uniqueBlobIds.size();

    for (std::size_t batchBegin = 0; batchBegin < totalUnique; batchBegin += kTileBatchSize) {
        const std::size_t batchEnd = std::min(totalUnique, batchBegin + kTileBatchSize);
        const std::size_t count = batchEnd - batchBegin;

        std::vector<std::vector<std::uint8_t>> rawCompPayloads(count);
        for (std::size_t k = 0; k < count; ++k) {
            const BlobIndexEntryV2& entry = blobTable[uniqueBlobIds[batchBegin + k]];
            if (entry.compressedSize == 0
                || entry.compressedSize > kMaxSafeBlobBytes
                || entry.offset > fileSize
                || entry.compressedSize > fileSize - entry.offset) {
                if (errorOut) {
                    *errorOut = QStringLiteral("工程像素分块偏移或尺寸损坏。");
                }
                return false;
            }
            rawCompPayloads[k].resize(entry.compressedSize);
            if (!readExactAt(file, entry.offset, rawCompPayloads[k].data(), entry.compressedSize)) {
                if (errorOut) {
                    *errorOut = QStringLiteral("读取工程像素分块失败。");
                }
                return false;
            }
        }

        std::vector<std::shared_ptr<core::Tile>> batchOut(count);
        std::atomic<bool> batchOk{true};

        auto decodeRange = [&](std::size_t localB, std::size_t localE) {
            for (std::size_t k = localB; k < localE; ++k) {
                if (!batchOk.load(std::memory_order_relaxed)) {
                    return;
                }
                const BlobIndexEntryV2& entry = blobTable[uniqueBlobIds[batchBegin + k]];
                const auto& comp = rawCompPayloads[k];
                if (crc32Ieee(comp.data(), comp.size()) != entry.payloadCrc32) {
                    batchOk.store(false, std::memory_order_relaxed);
                    return;
                }
                const core::PixelFormat fmt = (entry.blobKind == static_cast<std::uint8_t>(BlobKind::TileAlpha8))
                    ? core::PixelFormat::Alpha8
                    : core::PixelFormat::Rgba8Premul;
                auto tile = std::make_shared<core::Tile>(fmt, false);
                if (!decodeTilePayload(
                        comp.data(),
                        comp.size(),
                        static_cast<TileCodec>(entry.codec),
                        entry.flags,
                        fmt,
                        *tile)) {
                    batchOk.store(false, std::memory_order_relaxed);
                    return;
                }
                batchOut[k] = std::move(tile);
            }
        };

        if (count >= 16U && hwThreads > 1U) {
            const std::size_t workers = std::min<std::size_t>(hwThreads, (count + 7U) / 8U);
            const std::size_t chunk = (count + workers - 1U) / workers;
            std::vector<std::thread> pool;
            pool.reserve(workers);
            for (std::size_t w = 0; w < workers; ++w) {
                const std::size_t b = w * chunk;
                const std::size_t e = std::min(count, b + chunk);
                if (b < e) {
                    pool.emplace_back(decodeRange, b, e);
                }
            }
            for (auto& th : pool) {
                th.join();
            }
        } else {
            decodeRange(0, count);
        }

        if (!batchOk.load(std::memory_order_relaxed)) {
            if (errorOut) {
                *errorOut = QStringLiteral("工程像素分块校验或解压失败（文件可能损坏）。");
            }
            return false;
        }

        for (std::size_t k = 0; k < count; ++k) {
            const std::uint32_t bId = uniqueBlobIds[batchBegin + k];
            loadedIndex->savedTilesByContentId[batchOut[k]->contentId()] = blobTable[bId];
            decodedTiles[bId] = std::move(batchOut[k]);
        }

        const int pct = 12 + static_cast<int>((static_cast<double>(batchEnd) / static_cast<double>(std::max<std::size_t>(1, totalUnique))) * 70.0);
        reportProgress(pct, QStringLiteral("正在并行解码图像分块 (%1 / %2)...").arg(batchEnd).arg(totalUnique));
    }

    // 装配图层 PaintDevice（天然恢复跨图层 COW 指针共享）并多线程重建 Mipmap 金字塔
    reportProgress(86, QStringLiteral("正在构建多级画布金字塔..."));
    for (auto& pending : pendingLayers) {
        pending.device->reserveTiles(pending.records.size());
        for (const auto& rec : pending.records) {
            if (decodedTiles[rec.blobIndex]) {
                pending.device->setTile(core::TileCoord{rec.tx, rec.ty}, decodedTiles[rec.blobIndex]);
            }
        }
        if (pending.device->allocatedTileCount() > 0 && pending.rasterLayer) {
            pending.rasterLayer->rebuildPyramid(pending.baseSize);
        }
    }

    if (outState.selectionMask && !selectionRecords.empty()) {
        outState.selectionMask->reserveTiles(selectionRecords.size());
        for (const auto& rec : selectionRecords) {
            if (decodedTiles[rec.blobIndex]) {
                outState.selectionMask->setTile(core::TileCoord{rec.tx, rec.ty}, decodedTiles[rec.blobIndex]);
            }
        }
    }

    if (originalImageDev && !originalImageRecords.empty()
        && outState.originalImageSize.isValid() && !outState.originalImageSize.isEmpty()) {
        originalImageDev->reserveTiles(originalImageRecords.size());
        for (const auto& rec : originalImageRecords) {
            if (decodedTiles[rec.blobIndex]) {
                originalImageDev->setTile(core::TileCoord{rec.tx, rec.ty}, decodedTiles[rec.blobIndex]);
            }
        }
        auto origPyr = std::make_shared<core::TiledPyramid>(std::move(originalImageDev));
        origPyr->rebuildAll(outState.originalImageSize);
        outState.originalPyramid = std::move(origPyr);
    }

    outState.storageIndex = std::move(loadedIndex);
    reportProgress(100, QStringLiteral("工程加载完成"));
    return true;
}

bool ProjectSerializer::loadProject(
    doc::Document& document,
    const QString& filePath,
    QString* errorOut,
    const ProjectProgressFn& onProgress)
{
    doc::RestoredProjectState state;
    if (!loadProjectToState(filePath, state, errorOut, onProgress)) {
        return false;
    }
    document.restoreProjectState(std::move(state));
    return true;
}

QImage ProjectSerializer::readPreviewThumbnail(const QString& filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const std::uint64_t fileSize = static_cast<std::uint64_t>(file.size());
    if (fileSize < kHeaderBytes + kFooterBytes) {
        return {};
    }

    std::array<std::uint8_t, kHeaderBytes> hdrBuf{};
    FileHeaderV2 hdr{};
    if (!readExactAt(file, 0, hdrBuf.data(), kHeaderBytes)
        || !deserializeHeader(hdrBuf.data(), kHeaderBytes, hdr)
        || hdr.activeFooterOffset + kFooterBytes > fileSize) {
        return {};
    }

    std::array<std::uint8_t, kFooterBytes> ftrBuf{};
    CommitFooterV2 footer{};
    if (!readExactAt(file, hdr.activeFooterOffset, ftrBuf.data(), kFooterBytes)
        || !deserializeFooter(ftrBuf.data(), kFooterBytes, footer)
        || footer.previewBlobIndex == 0xFFFFFFFFU
        || footer.previewBlobIndex >= footer.blobCount) {
        return {};
    }

    const std::size_t rawTableBytes = static_cast<std::size_t>(footer.blobCount) * kBlobEntryBytes;
    if (footer.blobTableCompSize == 0 || footer.blobTableOffset + footer.blobTableCompSize > fileSize) {
        return {};
    }
    std::vector<std::uint8_t> rawTable(rawTableBytes);
    if (footer.blobTableCompSize == rawTableBytes) {
        if (!readExactAt(file, footer.blobTableOffset, rawTable.data(), rawTableBytes)) {
            return {};
        }
    } else {
        std::vector<std::uint8_t> compTable(footer.blobTableCompSize);
        if (!readExactAt(file, footer.blobTableOffset, compTable.data(), compTable.size())
            || !lz4DecompressBlock(compTable.data(), compTable.size(), rawTable.data(), rawTable.size())) {
            return {};
        }
    }

    const BlobIndexEntryV2 entry = deserializeBlobEntry(
        rawTable.data() + static_cast<std::size_t>(footer.previewBlobIndex) * kBlobEntryBytes);
    std::vector<std::uint8_t> packed;
    if (!readAndDecodeAuxBlob(file, fileSize, entry, packed, nullptr) || packed.size() < 8U) {
        return {};
    }
    const int w = static_cast<int>(getU32(packed.data() + 0));
    const int h = static_cast<int>(getU32(packed.data() + 4));
    if (w <= 0 || h <= 0 || packed.size() != 8U + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U) {
        return {};
    }

    QImage img(w, h, QImage::Format_RGBA8888_Premultiplied);
    const std::size_t rowBytes = static_cast<std::size_t>(w) * 4U;
    for (int y = 0; y < h; ++y) {
        std::memcpy(img.scanLine(y), packed.data() + 8U + static_cast<std::size_t>(y) * rowBytes, rowBytes);
    }
    return img;
}

} // namespace yh::io
