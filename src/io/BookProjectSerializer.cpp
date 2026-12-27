#include "io/BookProjectSerializer.h"

#include "core/Tile.h"
#include "io/FastTileCodec.h"
#include "io/ProjectFormatV2.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <io.h>
#include <windows.h>
#endif

namespace yh::io {

namespace {

using namespace format_v2;

constexpr std::size_t kIoBufferBytes = 4U * 1024U * 1024U;
constexpr std::size_t kTileBatchCount = 512U;
constexpr double kMaxDeadSpaceRatio = 0.35;
constexpr std::uint64_t kMinCompactionDeadBytes = 4ULL * 1024ULL * 1024ULL;

struct SavedBookProjectIndex {
    QString canonicalPath;
    std::uint64_t sessionUuidLo = 0;
    std::uint64_t sessionUuidHi = 0;
    std::uint64_t generation = 0;
    std::uint64_t fileEndOffset = 0;
    std::unordered_map<std::uint64_t, BlobIndexEntryV2> savedTilesByContentId;
};

void generateSessionUuid(std::uint64_t& lo, std::uint64_t& hi) noexcept
{
    const QByteArray bytes = QUuid::createUuid().toRfc4122();
    lo = 0;
    hi = 0;
    if (bytes.size() >= 16) {
        std::memcpy(&lo, bytes.constData(), 8);
        std::memcpy(&hi, bytes.constData() + 8, 8);
    }
    if (lo == 0 && hi == 0) {
        lo = 0x9E3779B97F4A7C15ULL;
        hi = 0xBF58476D1CE4E5B9ULL;
    }
}

QString normalizePathKey(const QString& filePath)
{
    const QFileInfo fi(filePath);
    const QString canon = fi.canonicalFilePath();
    const QString resolved = canon.isEmpty() ? fi.absoluteFilePath() : canon;
#ifdef _WIN32
    return resolved.toLower();
#else
    return resolved;
#endif
}

bool flushFileToDisk(QFile& file)
{
    if (!file.flush()) {
        return false;
    }
#ifdef _WIN32
    const int fd = file.handle();
    if (fd >= 0) {
        const auto h = reinterpret_cast<HANDLE>(_get_osfhandle(fd));
        if (h != INVALID_HANDLE_VALUE && h != nullptr) {
            FlushFileBuffers(h);
        }
    }
#endif
    return true;
}

class BufferedWriter {
public:
    explicit BufferedWriter(QIODevice& device, std::uint64_t startOffset = 0)
        : m_device(device)
        , m_offset(startOffset)
    {
        m_buf.reserve(kIoBufferBytes);
    }

    std::uint64_t offset() const noexcept { return m_offset; }

    bool write(const void* data, std::size_t size)
    {
        if (size == 0) {
            return true;
        }
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        if (size >= kIoBufferBytes) {
            if (!flush()) {
                return false;
            }
            std::size_t written = 0;
            while (written < size) {
                const qint64 n = m_device.write(
                    reinterpret_cast<const char*>(bytes + written),
                    static_cast<qint64>(size - written));
                if (n <= 0) {
                    return false;
                }
                written += static_cast<std::size_t>(n);
            }
            m_offset += size;
            return true;
        }
        if (m_buf.size() + size > kIoBufferBytes) {
            if (!flush()) {
                return false;
            }
        }
        const std::size_t oldSz = m_buf.size();
        m_buf.resize(oldSz + size);
        std::memcpy(m_buf.data() + oldSz, bytes, size);
        m_offset += size;
        return true;
    }

    bool flush()
    {
        if (m_buf.empty()) {
            return true;
        }
        std::size_t written = 0;
        while (written < m_buf.size()) {
            const qint64 n = m_device.write(
                reinterpret_cast<const char*>(m_buf.data() + written),
                static_cast<qint64>(m_buf.size() - written));
            if (n <= 0) {
                return false;
            }
            written += static_cast<std::size_t>(n);
        }
        m_buf.clear();
        return true;
    }

private:
    QIODevice& m_device;
    std::uint64_t m_offset = 0;
    std::vector<std::uint8_t> m_buf;
};

bool readExactAt(QFile& file, std::uint64_t offset, void* dst, std::size_t size)
{
    if (size == 0) {
        return true;
    }
    if (!file.seek(static_cast<qint64>(offset))) {
        return false;
    }
    auto* out = static_cast<char*>(dst);
    std::size_t got = 0;
    while (got < size) {
        const qint64 n = file.read(out + got, static_cast<qint64>(size - got));
        if (n <= 0) {
            return false;
        }
        got += static_cast<std::size_t>(n);
    }
    return true;
}

bool writeAuxiliaryBlob(
    BufferedWriter& writer,
    BlobKind kind,
    const std::uint8_t* rawData,
    std::size_t rawSize,
    std::vector<BlobIndexEntryV2>& blobTable,
    std::uint32_t& outBlobIndex)
{
    std::vector<std::uint8_t> compBuf;
    TileCodec codec = TileCodec::Raw;
    const std::uint8_t* payload = rawData;
    std::size_t payloadSize = rawSize;

    if (rawSize > 64) {
        compBuf.resize(lz4CompressBound(rawSize));
        const std::size_t compSz = lz4CompressBlock(rawData, rawSize, compBuf.data(), compBuf.size());
        if (compSz > 0 && compSz + 16 < rawSize) {
            compBuf.resize(compSz);
            payload = compBuf.data();
            payloadSize = compSz;
            codec = TileCodec::Lz4Raw;
        }
    }

    BlobIndexEntryV2 entry;
    entry.offset = writer.offset();
    entry.compressedSize = static_cast<std::uint32_t>(payloadSize);
    entry.uncompressedSize = static_cast<std::uint32_t>(rawSize);
    entry.payloadCrc32 = crc32Ieee(payload, payloadSize);
    entry.blobKind = static_cast<std::uint8_t>(kind);
    entry.codec = static_cast<std::uint8_t>(codec);
    entry.contentHash64 = hash64Content(rawData, rawSize);

    if (!writer.write(payload, payloadSize)) {
        return false;
    }
    outBlobIndex = static_cast<std::uint32_t>(blobTable.size());
    blobTable.push_back(entry);
    return true;
}

bool readAuxiliaryBlob(
    QFile& file,
    std::uint64_t fileSize,
    const BlobIndexEntryV2& entry,
    std::vector<std::uint8_t>& outRaw,
    QString* errorOut)
{
    if (entry.offset + entry.compressedSize > fileSize) {
        if (errorOut) {
            *errorOut = QStringLiteral("古籍工程数据块偏移越界。");
        }
        return false;
    }
    std::vector<std::uint8_t> diskBuf(entry.compressedSize);
    if (!readExactAt(file, entry.offset, diskBuf.data(), diskBuf.size())) {
        if (errorOut) {
            *errorOut = QStringLiteral("读取古籍工程数据块失败。");
        }
        return false;
    }
    if (crc32Ieee(diskBuf.data(), diskBuf.size()) != entry.payloadCrc32) {
        if (errorOut) {
            *errorOut = QStringLiteral("古籍工程数据块 CRC32 校验失败（文件可能已损坏）。");
        }
        return false;
    }
    const auto codec = static_cast<TileCodec>(entry.codec);
    if (codec == TileCodec::Raw) {
        outRaw = std::move(diskBuf);
        return outRaw.size() == entry.uncompressedSize;
    }
    if (codec == TileCodec::Lz4Raw) {
        outRaw.resize(entry.uncompressedSize);
        if (!lz4DecompressBlock(diskBuf.data(), diskBuf.size(), outRaw.data(), outRaw.size())) {
            if (errorOut) {
                *errorOut = QStringLiteral("古籍工程数据块 LZ4 解压失败。");
            }
            return false;
        }
        return true;
    }
    if (errorOut) {
        *errorOut = QStringLiteral("未知的古籍工程辅助数据编码格式。");
    }
    return false;
}

QJsonObject rectifyToJson(const book::BookRectifyState& r)
{
    QJsonObject o;
    o[QStringLiteral("applied")] = r.applied;
    o[QStringLiteral("statusCode")] = r.statusCode;
    o[QStringLiteral("statusSummary")] = r.statusSummary;
    o[QStringLiteral("rotationCW")] = r.rotationCW;
    o[QStringLiteral("passes")] = r.passes;
    o[QStringLiteral("sharpenAmount")] = r.sharpenAmount;
    QJsonArray warnArr;
    for (const QString& w : r.warnings) {
        warnArr.append(w);
    }
    o[QStringLiteral("warnings")] = warnArr;
    return o;
}

book::BookRectifyState rectifyFromJson(const QJsonObject& o)
{
    book::BookRectifyState r;
    r.applied = o[QStringLiteral("applied")].toBool(false);
    r.statusCode = o[QStringLiteral("statusCode")].toString();
    r.statusSummary = o[QStringLiteral("statusSummary")].toString();
    r.rotationCW = o[QStringLiteral("rotationCW")].toInt(0);
    r.passes = o[QStringLiteral("passes")].toInt(0);
    r.sharpenAmount = o[QStringLiteral("sharpenAmount")].toDouble(0.0);
    for (const QJsonValue& v : o[QStringLiteral("warnings")].toArray()) {
        const QString w = v.toString();
        if (!w.isEmpty()) {
            r.warnings.append(w);
        }
    }
    return r;
}

QJsonObject textLayoutToJson(const book::BookTextLayoutState& t)
{
    QJsonObject o;
    o[QStringLiteral("direction")] = static_cast<int>(t.direction);
    o[QStringLiteral("detectedDirection")] = static_cast<int>(t.detectedDirection);
    o[QStringLiteral("detectorBackend")] = t.detectorBackend;
    o[QStringLiteral("confidence")] = static_cast<double>(t.confidence);
    o[QStringLiteral("showBoxes")] = t.showBoxes;
    QJsonArray boxesArr;
    for (const auto& b : t.boxes) {
        QJsonObject bo;
        bo[QStringLiteral("id")] = b.id.toString(QUuid::WithoutBraces);
        bo[QStringLiteral("x")] = b.bounds.x();
        bo[QStringLiteral("y")] = b.bounds.y();
        bo[QStringLiteral("w")] = b.bounds.width();
        bo[QStringLiteral("h")] = b.bounds.height();
        bo[QStringLiteral("lineIndex")] = b.lineIndex;
        bo[QStringLiteral("orderIndex")] = b.orderIndex;
        bo[QStringLiteral("confidence")] = static_cast<double>(b.confidence);
        bo[QStringLiteral("isLineBox")] = b.isLineBox;
        bo[QStringLiteral("recognizedText")] = b.recognizedText;
        boxesArr.append(bo);
    }
    o[QStringLiteral("boxes")] = boxesArr;
    return o;
}

book::BookTextLayoutState textLayoutFromJson(const QJsonObject& o)
{
    book::BookTextLayoutState t;
    t.direction = static_cast<book::TextReadingDirection>(o[QStringLiteral("direction")].toInt(0));
    t.detectedDirection = static_cast<book::TextReadingDirection>(o[QStringLiteral("detectedDirection")].toInt(3));
    t.detectorBackend = o[QStringLiteral("detectorBackend")].toString();
    t.confidence = static_cast<float>(o[QStringLiteral("confidence")].toDouble(0.0));
    t.showBoxes = o[QStringLiteral("showBoxes")].toBool(true);
    for (const QJsonValue& v : o[QStringLiteral("boxes")].toArray()) {
        const QJsonObject bo = v.toObject();
        book::BookTextBox b;
        const QUuid bid = QUuid::fromString(bo[QStringLiteral("id")].toString());
        if (!bid.isNull()) {
            b.id = bid;
        }
        b.bounds = QRectF(
            bo[QStringLiteral("x")].toDouble(),
            bo[QStringLiteral("y")].toDouble(),
            bo[QStringLiteral("w")].toDouble(),
            bo[QStringLiteral("h")].toDouble());
        b.lineIndex = bo[QStringLiteral("lineIndex")].toInt(0);
        b.orderIndex = bo[QStringLiteral("orderIndex")].toInt(0);
        b.confidence = static_cast<float>(bo[QStringLiteral("confidence")].toDouble(1.0));
        b.isLineBox = bo[QStringLiteral("isLineBox")].toBool(true);
        b.recognizedText = bo[QStringLiteral("recognizedText")].toString();
        t.boxes.push_back(std::move(b));
    }
    return t;
}

QJsonObject calligraphyToJson(const book::BookCalligraphyState& c)
{
    QJsonObject o;
    o[QStringLiteral("valid")] = c.valid;
    o[QStringLiteral("transcript")] = c.transcript;
    o[QStringLiteral("scriptStyle")] = c.scriptStyle;
    o[QStringLiteral("fontCategory")] = c.fontCategory;
    o[QStringLiteral("confidence")] = c.confidence;
    o[QStringLiteral("eraStyle")] = c.eraStyle;
    o[QStringLiteral("analysisMarkdown")] = c.analysisMarkdown;
    o[QStringLiteral("modelName")] = c.modelName;
    return o;
}

book::BookCalligraphyState calligraphyFromJson(const QJsonObject& o)
{
    book::BookCalligraphyState c;
    c.valid = o[QStringLiteral("valid")].toBool(false);
    c.transcript = o[QStringLiteral("transcript")].toString();
    c.scriptStyle = o[QStringLiteral("scriptStyle")].toString();
    c.fontCategory = o[QStringLiteral("fontCategory")].toString();
    c.confidence = o[QStringLiteral("confidence")].toDouble(0.0);
    c.eraStyle = o[QStringLiteral("eraStyle")].toString();
    c.analysisMarkdown = o[QStringLiteral("analysisMarkdown")].toString();
    c.modelName = o[QStringLiteral("modelName")].toString();
    return c;
}

QJsonObject bindingConfigToJson(const book::BookBindingConfig& b)
{
    QJsonObject o;
    o[QStringLiteral("style")] = static_cast<int>(b.style);
    o[QStringLiteral("rightToLeft")] = b.rightToLeft;
    o[QStringLiteral("topToBottom")] = b.topToBottom;
    o[QStringLiteral("verticalScroll")] = b.verticalScroll;
    o[QStringLiteral("marginPx")] = b.marginPx;
    o[QStringLiteral("overlapStepPx")] = b.overlapStepPx;
    o[QStringLiteral("addMountTexture")] = b.addMountTexture;
    o[QStringLiteral("addFoldShadow")] = b.addFoldShadow;
    o[QStringLiteral("mountColorHex")] = b.mountColorHex;
    return o;
}

book::BookBindingConfig bindingConfigFromJson(const QJsonObject& o)
{
    book::BookBindingConfig b;
    const int styleRaw = std::clamp(o[QStringLiteral("style")].toInt(0), 0, 5);
    b.style = static_cast<book::BookBindingStyle>(styleRaw);
    b.rightToLeft = o[QStringLiteral("rightToLeft")].toBool(true);
    b.topToBottom = o[QStringLiteral("topToBottom")].toBool(true);
    b.verticalScroll = o[QStringLiteral("verticalScroll")].toBool(false);
    b.marginPx = o[QStringLiteral("marginPx")].toInt(64);
    b.overlapStepPx = o[QStringLiteral("overlapStepPx")].toInt(96);
    b.addMountTexture = o[QStringLiteral("addMountTexture")].toBool(true);
    b.addFoldShadow = o[QStringLiteral("addFoldShadow")].toBool(true);
    b.mountColorHex = o[QStringLiteral("mountColorHex")].toString(QStringLiteral("#C9B795"));
    return b;
}

} // namespace

QString BookProjectSerializer::projectFileFilter()
{
    return QStringLiteral("云画古籍工程 (*.yhbook)");
}

BookDocumentSaveSnapshot BookProjectSerializer::captureSnapshot(const book::BookDocument& document)
{
    BookDocumentSaveSnapshot snap;
    snap.activePageIndex = document.activePageIndex();
    snap.bindingConfig = document.bindingConfig();
    snap.previousStorageIndex = document.storageIndex();
    snap.pages.reserve(static_cast<std::size_t>(document.pageCount()));

    for (const auto& page : document.pages()) {
        if (!page) {
            continue;
        }
        BookDocumentSaveSnapshot::PageSnap ps;
        ps.id = page->id();
        ps.name = page->name();
        ps.sourceFilePath = page->sourceFilePath();
        ps.pageSize = page->pageSize();
        ps.dpi = page->dpi();
        ps.isBoundOutput = page->isBoundOutput();
        if (auto disp = page->displayDeviceForRead()) {
            ps.displayDevice = disp->cloneShallow();
        }
        auto origPyr = page->originalPyramid();
        auto dispPyr = page->displayPyramid();
        ps.sameAsOriginal = (origPyr == dispPyr);
        if (ps.sameAsOriginal) {
            ps.originalSize = ps.pageSize;
            ps.originalDevice = ps.displayDevice;
        } else {
            ps.originalSize = origPyr ? origPyr->baseSize() : ps.pageSize;
            if (auto orig = page->originalDeviceForRead()) {
                ps.originalDevice = orig->cloneShallow();
            }
        }
        ps.rectify = page->rectifyState();
        ps.textLayout = page->textLayoutState();
        ps.calligraphy = page->calligraphyState();
        snap.pages.push_back(std::move(ps));
    }
    return snap;
}

bool BookProjectSerializer::saveSnapshot(
    const BookDocumentSaveSnapshot& snapshot,
    const QString& filePath,
    SaveMode mode,
    QString* errorOut,
    ProjectSaveStats* statsOut,
    std::shared_ptr<const void>* updatedIndexOut,
    const ProjectProgressFn& onProgress)
{
    QElapsedTimer timer;
    timer.start();

    auto reportProgress = [&](int pct, const QString& text) {
        if (onProgress) {
            onProgress(std::clamp(pct, 0, 100), text);
        }
    };

    if (filePath.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("古籍工程保存路径为空。");
        }
        return false;
    }

    reportProgress(2, QStringLiteral("正在收集古籍页面分块索引..."));

    struct UniqueTileRef {
        std::uint64_t contentId = 0;
        std::shared_ptr<const core::Tile> tile;
        std::uint32_t blobIndex = 0;
        bool reused = false;
    };

    std::vector<UniqueTileRef> uniqueTiles;
    std::unordered_map<std::uint64_t, std::size_t> contentIdToUniqueIdx;

    struct DeviceTileMapping {
        std::vector<TileMapRecordV2> records;
    };

    std::uint64_t totalTileRefs = 0;
    std::uint64_t totalRawPixelBytes = 0;

    auto collectDevice = [&](const std::shared_ptr<const core::PaintDevice>& dev) -> DeviceTileMapping {
        DeviceTileMapping map;
        if (!dev) {
            return map;
        }
        map.records.reserve(dev->allocatedTileCount());
        dev->forEachTile([&](core::TileCoord coord, const std::shared_ptr<core::Tile>& tile) {
            ++totalTileRefs;
            const std::uint64_t cid = tile->contentId();
            auto it = contentIdToUniqueIdx.find(cid);
            std::size_t uIdx = 0;
            if (it == contentIdToUniqueIdx.end()) {
                uIdx = uniqueTiles.size();
                contentIdToUniqueIdx.emplace(cid, uIdx);
                UniqueTileRef ref;
                ref.contentId = cid;
                ref.tile = tile;
                uniqueTiles.push_back(std::move(ref));
                totalRawPixelBytes += core::tileByteSize(tile->format());
            } else {
                uIdx = it->second;
            }
            map.records.push_back(TileMapRecordV2{coord.x, coord.y, static_cast<std::uint32_t>(uIdx)});
        });
        std::sort(map.records.begin(), map.records.end(), [](const TileMapRecordV2& a, const TileMapRecordV2& b) {
            return (a.ty != b.ty) ? (a.ty < b.ty) : (a.tx < b.tx);
        });
        return map;
    };

    std::vector<DeviceTileMapping> displayMaps;
    std::vector<DeviceTileMapping> originalMaps;
    displayMaps.reserve(snapshot.pages.size());
    originalMaps.reserve(snapshot.pages.size());

    for (const auto& page : snapshot.pages) {
        displayMaps.push_back(collectDevice(page.displayDevice));
        if (page.sameAsOriginal) {
            originalMaps.emplace_back();
        } else {
            originalMaps.push_back(collectDevice(page.originalDevice));
        }
    }

    // 校验是否可走毫秒级增量追加提交
    std::shared_ptr<const SavedBookProjectIndex> prevIdx;
    if (snapshot.previousStorageIndex) {
        prevIdx = std::static_pointer_cast<const SavedBookProjectIndex>(snapshot.previousStorageIndex);
    }

    bool useIncremental = false;
    std::uint64_t sessionLo = 0;
    std::uint64_t sessionHi = 0;
    std::uint64_t nextGeneration = 1;
    std::uint64_t appendStartOffset = 0;
    std::uint64_t reusedPayloadBytes = 0;
    std::uint64_t reusedCount = 0;

    if (mode == SaveMode::Auto
        && prevIdx
        && !prevIdx->canonicalPath.isEmpty()
        && prevIdx->canonicalPath == normalizePathKey(filePath)
        && QFileInfo::exists(filePath)) {
        QFile probe(filePath);
        if (probe.open(QIODevice::ReadOnly)) {
            const std::uint64_t diskSize = static_cast<std::uint64_t>(probe.size());
            std::array<std::uint8_t, kHeaderBytes> hdrBuf{};
            FileHeaderV2 diskHdr{};
            if (diskSize >= kHeaderBytes + kFooterBytes
                && readExactAt(probe, 0, hdrBuf.data(), kHeaderBytes)
                && deserializeHeaderWithMagic(hdrBuf.data(), kHeaderBytes, diskHdr, kBookHeaderMagic)
                && diskHdr.sessionUuidLo == prevIdx->sessionUuidLo
                && diskHdr.sessionUuidHi == prevIdx->sessionUuidHi
                && diskHdr.generation == prevIdx->generation
                && diskSize == prevIdx->fileEndOffset) {
                for (const auto& u : uniqueTiles) {
                    const auto it = prevIdx->savedTilesByContentId.find(u.contentId);
                    if (it != prevIdx->savedTilesByContentId.end()
                        && it->second.offset + it->second.compressedSize <= diskSize) {
                        reusedPayloadBytes += it->second.compressedSize;
                        ++reusedCount;
                    }
                }
                const std::uint64_t deadBytes = (diskSize > reusedPayloadBytes) ? (diskSize - reusedPayloadBytes) : 0ULL;
                const double deadRatio = (diskSize > 0)
                    ? (static_cast<double>(deadBytes) / static_cast<double>(diskSize))
                    : 0.0;
                if (deadBytes < kMinCompactionDeadBytes || deadRatio <= kMaxDeadSpaceRatio) {
                    useIncremental = true;
                    sessionLo = diskHdr.sessionUuidLo;
                    sessionHi = diskHdr.sessionUuidHi;
                    nextGeneration = diskHdr.generation + 1ULL;
                    appendStartOffset = diskSize;
                }
            }
        }
    }

    if (!useIncremental) {
        generateSessionUuid(sessionLo, sessionHi);
        nextGeneration = 1;
        reusedCount = 0;
    }

    std::vector<BlobIndexEntryV2> blobTable;
    blobTable.reserve(uniqueTiles.size() + snapshot.pages.size() * 2U + 4U);
    std::vector<std::size_t> tilesToEncode;
    tilesToEncode.reserve(uniqueTiles.size());

    auto newIndex = std::make_shared<SavedBookProjectIndex>();
    newIndex->sessionUuidLo = sessionLo;
    newIndex->sessionUuidHi = sessionHi;
    newIndex->generation = nextGeneration;
    if (useIncremental && prevIdx) {
        newIndex->savedTilesByContentId = prevIdx->savedTilesByContentId;
    }

    std::uint64_t livePayloadBytes = 0;
    for (std::size_t i = 0; i < uniqueTiles.size(); ++i) {
        auto& u = uniqueTiles[i];
        if (useIncremental && prevIdx) {
            const auto it = prevIdx->savedTilesByContentId.find(u.contentId);
            if (it != prevIdx->savedTilesByContentId.end()
                && it->second.offset + it->second.compressedSize <= appendStartOffset) {
                u.blobIndex = static_cast<std::uint32_t>(blobTable.size());
                u.reused = true;
                blobTable.push_back(it->second);
                livePayloadBytes += it->second.compressedSize;
                continue;
            }
        }
        u.blobIndex = static_cast<std::uint32_t>(blobTable.size());
        blobTable.emplace_back();
        tilesToEncode.push_back(i);
    }

    auto writeAllBlobsAndCommit = [&](BufferedWriter& writer) -> bool {
        const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
        const std::size_t totalEncode = tilesToEncode.size();
        std::size_t encodedSoFar = 0;

        for (std::size_t batchStart = 0; batchStart < totalEncode; batchStart += kTileBatchCount) {
            const std::size_t batchEnd = std::min(totalEncode, batchStart + kTileBatchCount);
            const std::size_t batchN = batchEnd - batchStart;
            std::vector<EncodedTileBlob> encoded(batchN);

            auto encodeRange = [&](std::size_t b, std::size_t e) {
                for (std::size_t k = b; k < e; ++k) {
                    const auto& u = uniqueTiles[tilesToEncode[batchStart + k]];
                    encoded[k] = encodeTilePayload(*u.tile);
                }
            };

            if (batchN >= 16 && hwThreads > 1) {
                const std::size_t workers = std::min<std::size_t>(hwThreads, batchN / 4);
                std::vector<std::thread> threads;
                threads.reserve(workers);
                const std::size_t chunk = (batchN + workers - 1) / workers;
                for (std::size_t w = 0; w < workers; ++w) {
                    const std::size_t b = w * chunk;
                    const std::size_t e = std::min(batchN, b + chunk);
                    if (b < e) {
                        threads.emplace_back(encodeRange, b, e);
                    }
                }
                for (auto& t : threads) {
                    t.join();
                }
            } else {
                encodeRange(0, batchN);
            }

            for (std::size_t k = 0; k < batchN; ++k) {
                const auto& u = uniqueTiles[tilesToEncode[batchStart + k]];
                const auto& enc = encoded[k];

                BlobIndexEntryV2 entry;
                entry.offset = writer.offset();
                entry.compressedSize = static_cast<std::uint32_t>(enc.payload.size());
                entry.uncompressedSize = enc.uncompressedSize;
                entry.payloadCrc32 = enc.payloadCrc32;
                entry.blobKind = static_cast<std::uint8_t>(
                    (u.tile->format() == core::PixelFormat::Alpha8)
                        ? BlobKind::TileAlpha8
                        : BlobKind::TileRgba8Premul);
                entry.codec = static_cast<std::uint8_t>(enc.codec);
                entry.flags = enc.flags;
                entry.contentHash64 = enc.contentHash64;

                if (!writer.write(enc.payload.data(), enc.payload.size())) {
                    return false;
                }
                blobTable[u.blobIndex] = entry;
                newIndex->savedTilesByContentId[u.contentId] = entry;
                livePayloadBytes += entry.compressedSize;
            }

            encodedSoFar += batchN;
            if (totalEncode > 0) {
                const int pct = 10 + static_cast<int>((encodedSoFar * 75U) / totalEncode);
                reportProgress(pct, QStringLiteral("正在高速压缩古籍页面分块... (%1%)").arg(pct));
            }
        }

        // 写入各页面 TileMap 并构建 Manifest JSON
        auto writeTileMapBlob = [&](const DeviceTileMapping& map, std::int64_t& outBlobIdx) -> bool {
            if (map.records.empty()) {
                outBlobIdx = -1;
                return true;
            }
            std::vector<std::uint8_t> raw(map.records.size() * kTileMapRecordBytes);
            for (std::size_t i = 0; i < map.records.size(); ++i) {
                TileMapRecordV2 rec = map.records[i];
                rec.blobIndex = uniqueTiles[rec.blobIndex].blobIndex;
                serializeTileMapRecord(rec, raw.data() + i * kTileMapRecordBytes);
            }
            std::uint32_t idx = 0;
            if (!writeAuxiliaryBlob(writer, BlobKind::TileMap, raw.data(), raw.size(), blobTable, idx)) {
                return false;
            }
            livePayloadBytes += blobTable[idx].compressedSize;
            outBlobIdx = static_cast<std::int64_t>(idx);
            return true;
        };

        reportProgress(88, QStringLiteral("正在写入古籍工程目录与元数据..."));

        QJsonArray pagesArr;
        for (std::size_t pi = 0; pi < snapshot.pages.size(); ++pi) {
            const auto& ps = snapshot.pages[pi];
            std::int64_t dispBlob = -1;
            std::int64_t origBlob = -1;
            if (!writeTileMapBlob(displayMaps[pi], dispBlob)) {
                return false;
            }
            if (ps.sameAsOriginal) {
                origBlob = dispBlob;
            } else if (!writeTileMapBlob(originalMaps[pi], origBlob)) {
                return false;
            }

            QJsonObject po;
            po[QStringLiteral("id")] = ps.id.toString(QUuid::WithoutBraces);
            po[QStringLiteral("name")] = ps.name;
            po[QStringLiteral("sourceFilePath")] = ps.sourceFilePath;
            po[QStringLiteral("width")] = ps.pageSize.width();
            po[QStringLiteral("height")] = ps.pageSize.height();
            po[QStringLiteral("dpi")] = ps.dpi;
            po[QStringLiteral("isBoundOutput")] = ps.isBoundOutput;
            po[QStringLiteral("displayTileMapBlob")] = static_cast<double>(dispBlob);
            po[QStringLiteral("sameAsOriginal")] = ps.sameAsOriginal;
            po[QStringLiteral("originalWidth")] = ps.originalSize.width();
            po[QStringLiteral("originalHeight")] = ps.originalSize.height();
            po[QStringLiteral("originalTileMapBlob")] = static_cast<double>(origBlob);
            po[QStringLiteral("rectify")] = rectifyToJson(ps.rectify);
            po[QStringLiteral("textLayout")] = textLayoutToJson(ps.textLayout);
            po[QStringLiteral("calligraphy")] = calligraphyToJson(ps.calligraphy);
            pagesArr.append(po);
        }

        QJsonObject manifest;
        manifest[QStringLiteral("format")] = QStringLiteral("yhbook");
        manifest[QStringLiteral("version")] = 2;
        manifest[QStringLiteral("activePageIndex")] = snapshot.activePageIndex;
        manifest[QStringLiteral("bindingConfig")] = bindingConfigToJson(snapshot.bindingConfig);
        manifest[QStringLiteral("pages")] = pagesArr;

        const QByteArray manifestRaw = QJsonDocument(manifest).toJson(QJsonDocument::Compact);

        // 序列化 BlobIndexTable (LZ4)
        const std::size_t blobTableRawBytes = blobTable.size() * kBlobEntryBytes;
        std::vector<std::uint8_t> blobTableRaw(blobTableRawBytes);
        for (std::size_t i = 0; i < blobTable.size(); ++i) {
            serializeBlobEntry(blobTable[i], blobTableRaw.data() + i * kBlobEntryBytes);
        }

        std::vector<std::uint8_t> blobTableComp;
        const std::uint8_t* btPtr = blobTableRaw.data();
        std::size_t btSize = blobTableRaw.size();
        if (blobTableRaw.size() > 64) {
            blobTableComp.resize(lz4CompressBound(blobTableRaw.size()));
            const std::size_t csz = lz4CompressBlock(
                blobTableRaw.data(), blobTableRaw.size(), blobTableComp.data(), blobTableComp.size());
            if (csz > 0 && csz < blobTableRaw.size()) {
                blobTableComp.resize(csz);
                btPtr = blobTableComp.data();
                btSize = csz;
            }
        }

        const std::uint64_t blobTableOffset = writer.offset();
        if (!writer.write(btPtr, btSize)) {
            return false;
        }

        std::vector<std::uint8_t> manifestComp;
        const auto* mfRawPtr = reinterpret_cast<const std::uint8_t*>(manifestRaw.constData());
        const std::size_t mfRawSize = static_cast<std::size_t>(manifestRaw.size());
        const std::uint8_t* mfPtr = mfRawPtr;
        std::size_t mfSize = mfRawSize;
        if (mfRawSize > 64) {
            manifestComp.resize(lz4CompressBound(mfRawSize));
            const std::size_t csz = lz4CompressBlock(mfRawPtr, mfRawSize, manifestComp.data(), manifestComp.size());
            if (csz > 0 && csz < mfRawSize) {
                manifestComp.resize(csz);
                mfPtr = manifestComp.data();
                mfSize = csz;
            }
        }

        const std::uint64_t manifestOffset = writer.offset();
        if (!writer.write(mfPtr, mfSize)) {
            return false;
        }

        CommitFooterV2 footer;
        footer.generation = nextGeneration;
        footer.blobTableOffset = blobTableOffset;
        footer.blobTableCompSize = static_cast<std::uint32_t>(btSize);
        footer.blobCount = static_cast<std::uint32_t>(blobTable.size());
        footer.manifestOffset = manifestOffset;
        footer.manifestCompSize = static_cast<std::uint32_t>(mfSize);
        footer.manifestRawSize = static_cast<std::uint32_t>(mfRawSize);
        footer.livePayloadBytes = livePayloadBytes + btSize + mfSize + kFooterBytes;
        footer.previewBlobIndex = 0xFFFFFFFFU;

        const std::uint64_t footerOffset = writer.offset();
        const auto footerBytes = serializeFooter(footer);
        if (!writer.write(footerBytes.data(), footerBytes.size()) || !writer.flush()) {
            return false;
        }

        newIndex->fileEndOffset = writer.offset();

        FileHeaderV2 header;
        header.formatMajor = kFormatMajor;
        header.formatMinor = kFormatMinor;
        header.headerFlags = useIncremental ? kHeaderFlagNone : kHeaderFlagCompacted;
        header.activeFooterOffset = footerOffset;
        header.activeFooterSize = kFooterBytes;
        header.generation = nextGeneration;
        header.sessionUuidLo = sessionLo;
        header.sessionUuidHi = sessionHi;

        const auto hdrBytes = serializeHeaderWithMagic(header, kBookHeaderMagic);
        if (useIncremental) {
            return true; // 增量路径在外层 FlushFileBuffers 后再原子回写头部
        }

        // 全量路径直接覆盖开头占位 64 字节
        (void)hdrBytes;
        return true;
    };

    if (useIncremental) {
        QFile file(filePath);
        if (!file.open(QIODevice::ReadWrite)) {
            if (errorOut) {
                *errorOut = file.errorString();
            }
            return false;
        }
        if (!file.seek(static_cast<qint64>(appendStartOffset))) {
            if (errorOut) {
                *errorOut = file.errorString();
            }
            return false;
        }

        BufferedWriter writer(file, appendStartOffset);
        if (!writeAllBlobsAndCommit(writer)) {
            if (errorOut) {
                *errorOut = file.errorString();
            }
            return false;
        }

        const std::uint64_t footerOffset = newIndex->fileEndOffset - kFooterBytes;
        if (!flushFileToDisk(file)) {
            if (errorOut) {
                *errorOut = file.errorString();
            }
            return false;
        }

        FileHeaderV2 header;
        header.formatMajor = kFormatMajor;
        header.formatMinor = kFormatMinor;
        header.headerFlags = kHeaderFlagNone;
        header.activeFooterOffset = footerOffset;
        header.activeFooterSize = kFooterBytes;
        header.generation = nextGeneration;
        header.sessionUuidLo = sessionLo;
        header.sessionUuidHi = sessionHi;

        const auto hdrBytes = serializeHeaderWithMagic(header, kBookHeaderMagic);
        if (!file.seek(0)
            || file.write(reinterpret_cast<const char*>(hdrBytes.data()), static_cast<qint64>(hdrBytes.size()))
                != static_cast<qint64>(hdrBytes.size())
            || !flushFileToDisk(file)) {
            if (errorOut) {
                *errorOut = file.errorString();
            }
            return false;
        }
    } else {
        QSaveFile saveFile(filePath);
        if (!saveFile.open(QIODevice::WriteOnly)) {
            if (errorOut) {
                *errorOut = saveFile.errorString();
            }
            return false;
        }
        std::array<std::uint8_t, kHeaderBytes> zeroHdr{};
        if (saveFile.write(reinterpret_cast<const char*>(zeroHdr.data()), static_cast<qint64>(zeroHdr.size()))
            != static_cast<qint64>(zeroHdr.size())) {
            saveFile.cancelWriting();
            if (errorOut) {
                *errorOut = saveFile.errorString();
            }
            return false;
        }

        BufferedWriter writer(saveFile, kHeaderBytes);
        if (!writeAllBlobsAndCommit(writer)) {
            saveFile.cancelWriting();
            if (errorOut) {
                *errorOut = saveFile.errorString();
            }
            return false;
        }

        const std::uint64_t footerOffset = newIndex->fileEndOffset - kFooterBytes;
        FileHeaderV2 header;
        header.formatMajor = kFormatMajor;
        header.formatMinor = kFormatMinor;
        header.headerFlags = kHeaderFlagCompacted;
        header.activeFooterOffset = footerOffset;
        header.activeFooterSize = kFooterBytes;
        header.generation = nextGeneration;
        header.sessionUuidLo = sessionLo;
        header.sessionUuidHi = sessionHi;

        const auto hdrBytes = serializeHeaderWithMagic(header, kBookHeaderMagic);
        if (!saveFile.seek(0)
            || saveFile.write(reinterpret_cast<const char*>(hdrBytes.data()), static_cast<qint64>(hdrBytes.size()))
                != static_cast<qint64>(hdrBytes.size())) {
            saveFile.cancelWriting();
            if (errorOut) {
                *errorOut = saveFile.errorString();
            }
            return false;
        }
        if (!saveFile.commit()) {
            if (errorOut) {
                *errorOut = saveFile.errorString();
            }
            return false;
        }
    }

    newIndex->canonicalPath = normalizePathKey(filePath);
    if (updatedIndexOut) {
        *updatedIndexOut = newIndex;
    }

    reportProgress(100, QStringLiteral("古籍工程保存完成"));
    if (statsOut) {
        statsOut->incremental = useIncremental;
        statsOut->totalTiles = totalTileRefs;
        statsOut->uniqueBlobs = uniqueTiles.size();
        statsOut->reusedBlobs = reusedCount;
        statsOut->writtenBlobs = tilesToEncode.size();
        statsOut->rawPixelBytes = totalRawPixelBytes;
        statsOut->fileBytes = newIndex->fileEndOffset;
        statsOut->elapsedMs = timer.elapsed();
    }
    return true;
}

bool BookProjectSerializer::saveProject(
    book::BookDocument& document,
    const QString& filePath,
    QString* errorOut,
    SaveMode mode,
    ProjectSaveStats* statsOut,
    const ProjectProgressFn& onProgress)
{
    const BookDocumentSaveSnapshot snap = captureSnapshot(document);
    std::shared_ptr<const void> newIdx;
    if (!saveSnapshot(snap, filePath, mode, errorOut, statsOut, &newIdx, onProgress)) {
        return false;
    }
    document.setStorageIndex(std::move(newIdx));
    document.setFilePath(filePath);
    document.markSaved();
    return true;
}

bool BookProjectSerializer::loadProjectToState(
    const QString& filePath,
    book::RestoredBookProjectState& outState,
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
            *errorOut = QStringLiteral("古籍工程文件不完整或格式无效。");
        }
        return false;
    }

    reportProgress(5, QStringLiteral("正在校验古籍工程文件头..."));

    std::array<std::uint8_t, kHeaderBytes> hdrBuf{};
    FileHeaderV2 hdr{};
    if (!readExactAt(file, 0, hdrBuf.data(), kHeaderBytes)
        || !deserializeHeaderWithMagic(hdrBuf.data(), kHeaderBytes, hdr, kBookHeaderMagic)) {
        if (errorOut) {
            *errorOut = QStringLiteral("古籍工程文件头校验失败（非有效的 .yhbook 工程文件或文件已损坏）。");
        }
        return false;
    }

    if (hdr.activeFooterOffset < kHeaderBytes || hdr.activeFooterOffset + kFooterBytes > fileSize) {
        if (errorOut) {
            *errorOut = QStringLiteral("古籍工程提交尾偏移越界。");
        }
        return false;
    }

    std::array<std::uint8_t, kFooterBytes> ftrBuf{};
    CommitFooterV2 footer{};
    if (!readExactAt(file, hdr.activeFooterOffset, ftrBuf.data(), kFooterBytes)
        || !deserializeFooter(ftrBuf.data(), kFooterBytes, footer)
        || footer.generation != hdr.generation) {
        if (errorOut) {
            *errorOut = QStringLiteral("古籍工程提交尾 CRC32 校验失败或代际不匹配。");
        }
        return false;
    }

    const std::size_t blobTableRawBytes = static_cast<std::size_t>(footer.blobCount) * kBlobEntryBytes;
    if (footer.blobTableOffset + footer.blobTableCompSize > fileSize
        || footer.manifestOffset + footer.manifestCompSize > fileSize) {
        if (errorOut) {
            *errorOut = QStringLiteral("古籍工程索引表偏移越界。");
        }
        return false;
    }

    std::vector<std::uint8_t> btDisk(footer.blobTableCompSize);
    if (!readExactAt(file, footer.blobTableOffset, btDisk.data(), btDisk.size())) {
        if (errorOut) {
            *errorOut = file.errorString();
        }
        return false;
    }
    std::vector<std::uint8_t> btRaw;
    if (footer.blobTableCompSize == blobTableRawBytes) {
        btRaw = std::move(btDisk);
    } else {
        btRaw.resize(blobTableRawBytes);
        if (!lz4DecompressBlock(btDisk.data(), btDisk.size(), btRaw.data(), btRaw.size())) {
            if (errorOut) {
                *errorOut = QStringLiteral("古籍工程分块索引表解压失败。");
            }
            return false;
        }
    }

    std::vector<BlobIndexEntryV2> blobTable(footer.blobCount);
    for (std::uint32_t i = 0; i < footer.blobCount; ++i) {
        blobTable[i] = deserializeBlobEntry(btRaw.data() + static_cast<std::size_t>(i) * kBlobEntryBytes);
    }

    std::vector<std::uint8_t> mfDisk(footer.manifestCompSize);
    if (!readExactAt(file, footer.manifestOffset, mfDisk.data(), mfDisk.size())) {
        if (errorOut) {
            *errorOut = file.errorString();
        }
        return false;
    }
    QByteArray mfRaw(static_cast<int>(footer.manifestRawSize), Qt::Uninitialized);
    if (footer.manifestCompSize == footer.manifestRawSize) {
        std::memcpy(mfRaw.data(), mfDisk.data(), mfDisk.size());
    } else if (!lz4DecompressBlock(
                   mfDisk.data(),
                   mfDisk.size(),
                   reinterpret_cast<std::uint8_t*>(mfRaw.data()),
                   footer.manifestRawSize)) {
        if (errorOut) {
            *errorOut = QStringLiteral("古籍工程元数据解压失败。");
        }
        return false;
    }

    QJsonParseError parseErr{};
    const QJsonDocument mfDoc = QJsonDocument::fromJson(mfRaw, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !mfDoc.isObject()) {
        if (errorOut) {
            *errorOut = QStringLiteral("古籍工程元数据 JSON 解析失败：%1").arg(parseErr.errorString());
        }
        return false;
    }
    const QJsonObject root = mfDoc.object();
    const QJsonArray pagesArr = root[QStringLiteral("pages")].toArray();

    reportProgress(15, QStringLiteral("正在顺序读取并并行解码古籍页面..."));

    struct ParsedPageTileMaps {
        std::vector<TileMapRecordV2> displayRecords;
        std::vector<TileMapRecordV2> originalRecords;
    };
    std::vector<ParsedPageTileMaps> pageMaps(static_cast<std::size_t>(pagesArr.size()));
    std::unordered_map<std::uint32_t, std::shared_ptr<core::Tile>> decodedTiles;

    auto readTileMapBlob = [&](std::int64_t blobIdx, std::vector<TileMapRecordV2>& outRecs) -> bool {
        if (blobIdx < 0) {
            return true;
        }
        if (static_cast<std::uint64_t>(blobIdx) >= blobTable.size()) {
            if (errorOut) {
                *errorOut = QStringLiteral("页面分块映射索引越界。");
            }
            return false;
        }
        std::vector<std::uint8_t> raw;
        if (!readAuxiliaryBlob(file, fileSize, blobTable[static_cast<std::size_t>(blobIdx)], raw, errorOut)) {
            return false;
        }
        if ((raw.size() % kTileMapRecordBytes) != 0) {
            if (errorOut) {
                *errorOut = QStringLiteral("页面分块映射表长度异常。");
            }
            return false;
        }
        const std::size_t count = raw.size() / kTileMapRecordBytes;
        outRecs.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            outRecs[i] = deserializeTileMapRecord(raw.data() + i * kTileMapRecordBytes);
            if (outRecs[i].blobIndex >= blobTable.size()) {
                if (errorOut) {
                    *errorOut = QStringLiteral("页面像素分块索引越界。");
                }
                return false;
            }
            decodedTiles.emplace(outRecs[i].blobIndex, nullptr);
        }
        return true;
    };

    for (int i = 0; i < pagesArr.size(); ++i) {
        const QJsonObject po = pagesArr[i].toObject();
        const auto dispBlob = static_cast<std::int64_t>(po[QStringLiteral("displayTileMapBlob")].toDouble(-1.0));
        const bool sameOrig = po[QStringLiteral("sameAsOriginal")].toBool(true);
        const auto origBlob = static_cast<std::int64_t>(po[QStringLiteral("originalTileMapBlob")].toDouble(-1.0));
        if (!readTileMapBlob(dispBlob, pageMaps[static_cast<std::size_t>(i)].displayRecords)) {
            return false;
        }
        if (!sameOrig && origBlob != dispBlob) {
            if (!readTileMapBlob(origBlob, pageMaps[static_cast<std::size_t>(i)].originalRecords)) {
                return false;
            }
        }
    }

    // 按磁盘偏移升序排序唯一像素分块，顺序读盘 + 分批并行解压
    std::vector<std::uint32_t> sortedBlobIds;
    sortedBlobIds.reserve(decodedTiles.size());
    for (const auto& [bid, _] : decodedTiles) {
        sortedBlobIds.push_back(bid);
    }
    std::sort(sortedBlobIds.begin(), sortedBlobIds.end(), [&](std::uint32_t a, std::uint32_t b) {
        return blobTable[a].offset < blobTable[b].offset;
    });

    auto restoredIdx = std::make_shared<SavedBookProjectIndex>();
    restoredIdx->canonicalPath = normalizePathKey(filePath);
    restoredIdx->sessionUuidLo = hdr.sessionUuidLo;
    restoredIdx->sessionUuidHi = hdr.sessionUuidHi;
    restoredIdx->generation = hdr.generation;
    restoredIdx->fileEndOffset = fileSize;

    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    const std::size_t totalUnique = sortedBlobIds.size();
    std::size_t doneCount = 0;

    for (std::size_t bStart = 0; bStart < totalUnique; bStart += kTileBatchCount) {
        const std::size_t bEnd = std::min(totalUnique, bStart + kTileBatchCount);
        const std::size_t bN = bEnd - bStart;

        std::vector<std::vector<std::uint8_t>> rawDisk(bN);
        for (std::size_t k = 0; k < bN; ++k) {
            const auto& e = blobTable[sortedBlobIds[bStart + k]];
            if (e.offset + e.compressedSize > fileSize) {
                if (errorOut) {
                    *errorOut = QStringLiteral("像素分块偏移越界。");
                }
                return false;
            }
            rawDisk[k].resize(e.compressedSize);
            if (!readExactAt(file, e.offset, rawDisk[k].data(), rawDisk[k].size())) {
                if (errorOut) {
                    *errorOut = file.errorString();
                }
                return false;
            }
        }

        std::vector<std::shared_ptr<core::Tile>> outBatch(bN);
        std::vector<bool> okFlags(bN, false);

        auto decodeRange = [&](std::size_t s, std::size_t eIdx) {
            for (std::size_t k = s; k < eIdx; ++k) {
                const auto& entry = blobTable[sortedBlobIds[bStart + k]];
                if (crc32Ieee(rawDisk[k].data(), rawDisk[k].size()) != entry.payloadCrc32) {
                    okFlags[k] = false;
                    continue;
                }
                const core::PixelFormat fmt = (static_cast<BlobKind>(entry.blobKind) == BlobKind::TileAlpha8)
                    ? core::PixelFormat::Alpha8
                    : core::PixelFormat::Rgba8Premul;
                auto tile = std::make_shared<core::Tile>(fmt, false);
                if (decodeTilePayload(
                        rawDisk[k].data(),
                        rawDisk[k].size(),
                        static_cast<TileCodec>(entry.codec),
                        entry.flags,
                        fmt,
                        *tile)) {
                    outBatch[k] = std::move(tile);
                    okFlags[k] = true;
                }
            }
        };

        if (bN >= 16 && hwThreads > 1) {
            const std::size_t workers = std::min<std::size_t>(hwThreads, bN / 4);
            std::vector<std::thread> threads;
            threads.reserve(workers);
            const std::size_t chunk = (bN + workers - 1) / workers;
            for (std::size_t w = 0; w < workers; ++w) {
                const std::size_t s = w * chunk;
                const std::size_t eIdx = std::min(bN, s + chunk);
                if (s < eIdx) {
                    threads.emplace_back(decodeRange, s, eIdx);
                }
            }
            for (auto& t : threads) {
                t.join();
            }
        } else {
            decodeRange(0, bN);
        }

        for (std::size_t k = 0; k < bN; ++k) {
            if (!okFlags[k] || !outBatch[k]) {
                if (errorOut) {
                    *errorOut = QStringLiteral("古籍页面像素分块 CRC32 校验失败或解压损坏。");
                }
                return false;
            }
            const std::uint32_t bid = sortedBlobIds[bStart + k];
            restoredIdx->savedTilesByContentId[outBatch[k]->contentId()] = blobTable[bid];
            decodedTiles[bid] = std::move(outBatch[k]);
        }

        doneCount += bN;
        if (totalUnique > 0) {
            const int pct = 15 + static_cast<int>((doneCount * 65U) / totalUnique);
            reportProgress(pct, QStringLiteral("正在并行解码古籍页面分块... (%1%)").arg(pct));
        }
    }

    reportProgress(85, QStringLiteral("正在构建古籍页面金字塔..."));

    auto buildDevice = [&](const std::vector<TileMapRecordV2>& recs) -> std::shared_ptr<core::PaintDevice> {
        auto dev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
        dev->reserveTiles(recs.size());
        for (const auto& r : recs) {
            auto it = decodedTiles.find(r.blobIndex);
            if (it != decodedTiles.end() && it->second) {
                dev->setTile({r.tx, r.ty}, it->second);
            }
        }
        return dev;
    };

    outState = book::RestoredBookProjectState{};
    outState.filePath = filePath;
    outState.activePageIndex = root[QStringLiteral("activePageIndex")].toInt(pagesArr.isEmpty() ? -1 : 0);
    outState.bindingConfig = bindingConfigFromJson(root[QStringLiteral("bindingConfig")].toObject());
    outState.storageIndex = restoredIdx;
    outState.pages.reserve(static_cast<std::size_t>(pagesArr.size()));

    for (int i = 0; i < pagesArr.size(); ++i) {
        const QJsonObject po = pagesArr[i].toObject();
        const QUuid pid = QUuid::fromString(po[QStringLiteral("id")].toString());
        const QString name = po[QStringLiteral("name")].toString(QStringLiteral("第 %1 页").arg(i + 1));
        const QString srcPath = po[QStringLiteral("sourceFilePath")].toString();
        const QSize pSize(
            std::max(1, po[QStringLiteral("width")].toInt(1)),
            std::max(1, po[QStringLiteral("height")].toInt(1)));
        const double dpi = po[QStringLiteral("dpi")].toDouble(300.0);
        const bool sameOrig = po[QStringLiteral("sameAsOriginal")].toBool(true);

        auto dispDev = buildDevice(pageMaps[static_cast<std::size_t>(i)].displayRecords);
        auto dispPyr = std::make_shared<core::TiledPyramid>(std::move(dispDev));
        dispPyr->rebuildAll(pSize);
        std::shared_ptr<core::TiledPyramid> origPyr;
        if (sameOrig) {
            origPyr = dispPyr;
        } else {
            const QSize origSize(
                std::max(1, po[QStringLiteral("originalWidth")].toInt(pSize.width())),
                std::max(1, po[QStringLiteral("originalHeight")].toInt(pSize.height())));
            auto origDev = buildDevice(pageMaps[static_cast<std::size_t>(i)].originalRecords);
            origPyr = std::make_shared<core::TiledPyramid>(std::move(origDev));
            origPyr->rebuildAll(origSize);
        }

        auto page = std::make_shared<book::BookPage>(
            pid, name, pSize, std::move(dispPyr), std::move(origPyr), dpi, srcPath);
        page->setBoundOutput(po[QStringLiteral("isBoundOutput")].toBool(false));
        page->setRectifyState(rectifyFromJson(po[QStringLiteral("rectify")].toObject()));
        page->setTextLayoutState(textLayoutFromJson(po[QStringLiteral("textLayout")].toObject()));
        page->setCalligraphyState(calligraphyFromJson(po[QStringLiteral("calligraphy")].toObject()));
        outState.pages.push_back(std::move(page));
    }

    reportProgress(100, QStringLiteral("古籍工程加载完成"));
    return true;
}

bool BookProjectSerializer::loadProject(
    book::BookDocument& document,
    const QString& filePath,
    QString* errorOut,
    const ProjectProgressFn& onProgress)
{
    book::RestoredBookProjectState state;
    if (!loadProjectToState(filePath, state, errorOut, onProgress)) {
        return false;
    }
    document.restoreProjectState(std::move(state));
    return true;
}

} // namespace yh::io
