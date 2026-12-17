#include "io/TiffCodec.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTransform>

#include <tiffio.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace yh::io {

namespace {

thread_local QString g_lastTiffError;

void silentTiffWarningHandler(const char* /*module*/, const char* /*fmt*/, va_list /*ap*/)
{
    // 忽略 Photoshop 私有标签等无害警告，避免 libtiff 在 Windows 上弹出默认对话框
}

void captureTiffErrorHandler(const char* module, const char* fmt, va_list ap)
{
    char buffer[1024];
    std::vsnprintf(buffer, sizeof(buffer), fmt, ap);
    if (module && module[0] != '\0') {
        g_lastTiffError = QStringLiteral("%1: %2")
            .arg(QString::fromLocal8Bit(module), QString::fromLocal8Bit(buffer));
    } else {
        g_lastTiffError = QString::fromLocal8Bit(buffer);
    }
}

void ensureTiffHandlersInstalled()
{
    static std::once_flag s_flag;
    std::call_once(s_flag, []() {
        TIFFSetWarningHandler(silentTiffWarningHandler);
        TIFFSetErrorHandler(captureTiffErrorHandler);
    });
}

struct TiffHandle {
    TIFF* ptr = nullptr;
    explicit TiffHandle(TIFF* p) noexcept : ptr(p) {}
    ~TiffHandle()
    {
        if (ptr) {
            TIFFClose(ptr);
        }
    }
    TiffHandle(const TiffHandle&) = delete;
    TiffHandle& operator=(const TiffHandle&) = delete;
};

TIFF* openTiffUnicode(const QString& filePath, const char* mode)
{
    ensureTiffHandlersInstalled();
    g_lastTiffError.clear();
#ifdef _WIN32
    const std::wstring wPath = filePath.toStdWString();
    return TIFFOpenW(wPath.c_str(), mode);
#else
    const QByteArray utf8 = filePath.toUtf8();
    return TIFFOpen(utf8.constData(), mode);
#endif
}

inline std::uint8_t u16ToU8(std::uint16_t v) noexcept
{
    return static_cast<std::uint8_t>((static_cast<std::uint32_t>(v) * 255U + 32767U) / 65535U);
}

inline std::uint8_t f32ToU8(float v) noexcept
{
    if (!std::isfinite(v)) {
        return 0;
    }
    return static_cast<std::uint8_t>(std::clamp(std::lround(v * 255.0f), 0L, 255L));
}

inline std::uint8_t premulByte(std::uint8_t c, std::uint8_t a) noexcept
{
    return static_cast<std::uint8_t>((static_cast<std::uint32_t>(c) * a + 127U) / 255U);
}

enum class AlphaKind {
    None,
    Premultiplied,
    Straight,
};

AlphaKind detectAlphaKind(TIFF* tif, uint16_t samplesPerPixel, uint16_t photometric)
{
    const uint16_t baseChannels = (photometric == PHOTOMETRIC_MINISWHITE || photometric == PHOTOMETRIC_MINISBLACK)
        ? 1
        : (photometric == PHOTOMETRIC_SEPARATED ? 4 : 3);
    if (samplesPerPixel <= baseChannels) {
        return AlphaKind::None;
    }

    uint16_t extraCount = 0;
    uint16_t* extraTypes = nullptr;
    if (TIFFGetField(tif, TIFFTAG_EXTRASAMPLES, &extraCount, &extraTypes) && extraCount > 0 && extraTypes) {
        if (extraTypes[0] == EXTRASAMPLE_ASSOCALPHA) {
            return AlphaKind::Premultiplied;
        }
        if (extraTypes[0] == EXTRASAMPLE_UNASSALPHA) {
            return AlphaKind::Straight;
        }
        // EXTRASAMPLE_UNSPECIFIED：按常见扫描/PS 习惯视为直通 Alpha，避免透明通道丢失
        return AlphaKind::Straight;
    }

    return AlphaKind::Straight;
}

template <typename SampleT>
void convertContigRowToRgba8Premul(
    const SampleT* src,
    std::uint8_t* dstRgba8,
    uint32_t pixelCount,
    uint16_t spp,
    uint16_t photometric,
    AlphaKind alphaKind)
{
    auto sampleToU8 = [](SampleT s) -> std::uint8_t {
        if constexpr (std::is_same_v<SampleT, std::uint8_t>) {
            return s;
        } else if constexpr (std::is_same_v<SampleT, std::uint16_t>) {
            return u16ToU8(s);
        } else {
            return f32ToU8(static_cast<float>(s));
        }
    };

    auto sampleToNorm = [](SampleT s) -> float {
        if constexpr (std::is_same_v<SampleT, std::uint8_t>) {
            return static_cast<float>(s) / 255.0f;
        } else if constexpr (std::is_same_v<SampleT, std::uint16_t>) {
            return static_cast<float>(s) / 65535.0f;
        } else {
            return std::clamp(static_cast<float>(s), 0.0f, 1.0f);
        }
    };

    for (uint32_t x = 0; x < pixelCount; ++x) {
        const SampleT* px = src + static_cast<std::size_t>(x) * spp;
        std::uint8_t* out = dstRgba8 + static_cast<std::size_t>(x) * 4;

        std::uint8_t r = 0;
        std::uint8_t g = 0;
        std::uint8_t b = 0;
        std::uint8_t a = 255;

        if (photometric == PHOTOMETRIC_MINISBLACK || photometric == PHOTOMETRIC_MINISWHITE) {
            std::uint8_t gray = sampleToU8(px[0]);
            if (photometric == PHOTOMETRIC_MINISWHITE) {
                gray = static_cast<std::uint8_t>(255U - gray);
            }
            r = g = b = gray;
            if (alphaKind != AlphaKind::None && spp >= 2) {
                a = sampleToU8(px[1]);
            }
        } else if (photometric == PHOTOMETRIC_RGB) {
            r = sampleToU8(px[0]);
            g = (spp >= 2) ? sampleToU8(px[1]) : r;
            b = (spp >= 3) ? sampleToU8(px[2]) : r;
            if (alphaKind != AlphaKind::None && spp >= 4) {
                a = sampleToU8(px[3]);
            }
        } else if (photometric == PHOTOMETRIC_SEPARATED && spp >= 4) {
            // CMYK -> RGB 转换（后续 M4 将通过 lcms2 ICC 色彩配置升级为色域精确转换）
            const float c = sampleToNorm(px[0]);
            const float m = sampleToNorm(px[1]);
            const float y = sampleToNorm(px[2]);
            const float k = sampleToNorm(px[3]);
            const float invK = 1.0f - k;
            r = f32ToU8((1.0f - c) * invK);
            g = f32ToU8((1.0f - m) * invK);
            b = f32ToU8((1.0f - y) * invK);
            if (alphaKind != AlphaKind::None && spp >= 5) {
                a = sampleToU8(px[4]);
            }
        }

        if (alphaKind == AlphaKind::Straight && a < 255) {
            r = premulByte(r, a);
            g = premulByte(g, a);
            b = premulByte(b, a);
        }

        out[0] = r;
        out[1] = g;
        out[2] = b;
        out[3] = a;
    }
}

QImage applyOrientation(const QImage& img, uint16_t orientation)
{
    switch (orientation) {
    case ORIENTATION_TOPRIGHT:
        return img.mirrored(true, false);
    case ORIENTATION_BOTRIGHT:
        return img.transformed(QTransform().rotate(180));
    case ORIENTATION_BOTLEFT:
        return img.mirrored(false, true);
    case ORIENTATION_LEFTTOP:
        return img.mirrored(true, false).transformed(QTransform().rotate(270));
    case ORIENTATION_RIGHTTOP:
        return img.transformed(QTransform().rotate(90));
    case ORIENTATION_RIGHTBOT:
        return img.mirrored(true, false).transformed(QTransform().rotate(90));
    case ORIENTATION_LEFTBOT:
        return img.transformed(QTransform().rotate(270));
    case ORIENTATION_TOPLEFT:
    default:
        return img;
    }
}

bool decodeDirectHighPrecision(
    TIFF* tif,
    uint32_t width,
    uint32_t height,
    uint16_t bitsPerSample,
    uint16_t samplesPerPixel,
    uint16_t photometric,
    uint16_t sampleFormat,
    uint16_t planarConfig,
    uint16_t orientation,
    QImage& outImage)
{
    if (planarConfig != PLANARCONFIG_CONTIG) {
        return false;
    }

    const bool supportedPhotometric = (photometric == PHOTOMETRIC_RGB)
        || (photometric == PHOTOMETRIC_MINISBLACK)
        || (photometric == PHOTOMETRIC_MINISWHITE)
        || (photometric == PHOTOMETRIC_SEPARATED && samplesPerPixel >= 4);
    if (!supportedPhotometric) {
        return false;
    }

    const bool isU8 = (bitsPerSample == 8) && (sampleFormat == SAMPLEFORMAT_UINT);
    const bool isU16 = (bitsPerSample == 16) && (sampleFormat == SAMPLEFORMAT_UINT);
    const bool isF32 = (bitsPerSample == 32) && (sampleFormat == SAMPLEFORMAT_IEEEFP);
    if (!isU8 && !isU16 && !isF32) {
        return false;
    }

    const AlphaKind alphaKind = detectAlphaKind(tif, samplesPerPixel, photometric);
    QImage result(static_cast<int>(width), static_cast<int>(height), QImage::Format_RGBA8888_Premultiplied);
    if (result.isNull()) {
        return false;
    }

    auto dispatchRow = [&](const std::uint8_t* rawRow, std::uint8_t* dstRow, uint32_t count) {
        if (isU8) {
            convertContigRowToRgba8Premul<std::uint8_t>(rawRow, dstRow, count, samplesPerPixel, photometric, alphaKind);
        } else if (isU16) {
            convertContigRowToRgba8Premul<std::uint16_t>(
                reinterpret_cast<const std::uint16_t*>(rawRow), dstRow, count, samplesPerPixel, photometric, alphaKind);
        } else {
            convertContigRowToRgba8Premul<float>(
                reinterpret_cast<const float*>(rawRow), dstRow, count, samplesPerPixel, photometric, alphaKind);
        }
    };

    if (TIFFIsTiled(tif)) {
        uint32_t tileW = 0;
        uint32_t tileH = 0;
        if (!TIFFGetField(tif, TIFFTAG_TILEWIDTH, &tileW) || !TIFFGetField(tif, TIFFTAG_TILELENGTH, &tileH)
            || tileW == 0 || tileH == 0) {
            return false;
        }

        const tmsize_t tileBytes = TIFFTileSize(tif);
        const tmsize_t tileRowBytes = TIFFTileRowSize(tif);
        if (tileBytes <= 0 || tileRowBytes <= 0) {
            return false;
        }

        std::vector<std::uint8_t> tileBuf(static_cast<std::size_t>(tileBytes));
        for (uint32_t ty = 0; ty < height; ty += tileH) {
            const uint32_t validH = std::min(tileH, height - ty);
            for (uint32_t tx = 0; tx < width; tx += tileW) {
                if (TIFFReadTile(tif, tileBuf.data(), tx, ty, 0, 0) < 0) {
                    return false;
                }
                const uint32_t validW = std::min(tileW, width - tx);
                for (uint32_t row = 0; row < validH; ++row) {
                    const std::uint8_t* srcRow = tileBuf.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(tileRowBytes);
                    std::uint8_t* dstRow = result.scanLine(static_cast<int>(ty + row)) + static_cast<std::size_t>(tx) * 4;
                    dispatchRow(srcRow, dstRow, validW);
                }
            }
        }
    } else {
        const tmsize_t scanlineBytes = TIFFScanlineSize(tif);
        if (scanlineBytes <= 0) {
            return false;
        }

        std::vector<std::uint8_t> lineBuf(static_cast<std::size_t>(scanlineBytes));
        for (uint32_t y = 0; y < height; ++y) {
            if (TIFFReadScanline(tif, lineBuf.data(), y, 0) < 0) {
                return false;
            }
            dispatchRow(lineBuf.data(), result.scanLine(static_cast<int>(y)), width);
        }
    }

    outImage = applyOrientation(result, orientation);
    return !outImage.isNull();
}

// 直接按 64 行条带或原 TIFF 分块流式写入 PaintDevice，避免分配整张 1GB+ QImage
bool decodeDirectToPaintDevice(
    TIFF* tif,
    uint32_t width,
    uint32_t height,
    uint16_t bitsPerSample,
    uint16_t samplesPerPixel,
    uint16_t photometric,
    uint16_t sampleFormat,
    uint16_t planarConfig,
    uint16_t orientation,
    core::PaintDevice& dstDevice)
{
    if (planarConfig != PLANARCONFIG_CONTIG || orientation != ORIENTATION_TOPLEFT) {
        return false;
    }

    const bool supportedPhotometric = (photometric == PHOTOMETRIC_RGB)
        || (photometric == PHOTOMETRIC_MINISBLACK)
        || (photometric == PHOTOMETRIC_MINISWHITE)
        || (photometric == PHOTOMETRIC_SEPARATED && samplesPerPixel >= 4);
    if (!supportedPhotometric) {
        return false;
    }

    const bool isU8 = (bitsPerSample == 8) && (sampleFormat == SAMPLEFORMAT_UINT);
    const bool isU16 = (bitsPerSample == 16) && (sampleFormat == SAMPLEFORMAT_UINT);
    const bool isF32 = (bitsPerSample == 32) && (sampleFormat == SAMPLEFORMAT_IEEEFP);
    if (!isU8 && !isU16 && !isF32) {
        return false;
    }

    const AlphaKind alphaKind = detectAlphaKind(tif, samplesPerPixel, photometric);
    const std::size_t expectedTiles = static_cast<std::size_t>((width + core::kTileSize - 1) / core::kTileSize)
        * static_cast<std::size_t>((height + core::kTileSize - 1) / core::kTileSize);
    dstDevice.clear();
    dstDevice.reserveTiles(expectedTiles);

    auto dispatchRow = [&](const std::uint8_t* rawRow, std::uint8_t* dstRow, uint32_t count) {
        if (isU8) {
            convertContigRowToRgba8Premul<std::uint8_t>(rawRow, dstRow, count, samplesPerPixel, photometric, alphaKind);
        } else if (isU16) {
            convertContigRowToRgba8Premul<std::uint16_t>(
                reinterpret_cast<const std::uint16_t*>(rawRow), dstRow, count, samplesPerPixel, photometric, alphaKind);
        } else {
            convertContigRowToRgba8Premul<float>(
                reinterpret_cast<const float*>(rawRow), dstRow, count, samplesPerPixel, photometric, alphaKind);
        }
    };

    if (TIFFIsTiled(tif)) {
        uint32_t tileW = 0;
        uint32_t tileH = 0;
        if (!TIFFGetField(tif, TIFFTAG_TILEWIDTH, &tileW) || !TIFFGetField(tif, TIFFTAG_TILELENGTH, &tileH)
            || tileW == 0 || tileH == 0) {
            return false;
        }

        const tmsize_t tileBytes = TIFFTileSize(tif);
        const tmsize_t tileRowBytes = TIFFTileRowSize(tif);
        if (tileBytes <= 0 || tileRowBytes <= 0) {
            return false;
        }

        std::vector<std::uint8_t> rawTile(static_cast<std::size_t>(tileBytes));
        std::vector<std::uint8_t> rgbaTile(static_cast<std::size_t>(tileW) * static_cast<std::size_t>(tileH) * 4U);
        const int rgbaTileStride = static_cast<int>(tileW * 4U);

        for (uint32_t ty = 0; ty < height; ty += tileH) {
            const uint32_t validH = std::min(tileH, height - ty);
            for (uint32_t tx = 0; tx < width; tx += tileW) {
                if (TIFFReadTile(tif, rawTile.data(), tx, ty, 0, 0) < 0) {
                    return false;
                }
                const uint32_t validW = std::min(tileW, width - tx);
                for (uint32_t row = 0; row < validH; ++row) {
                    const std::uint8_t* srcRow = rawTile.data()
                        + static_cast<std::size_t>(row) * static_cast<std::size_t>(tileRowBytes);
                    std::uint8_t* dstRow = rgbaTile.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(rgbaTileStride);
                    dispatchRow(srcRow, dstRow, validW);
                }
                dstDevice.writeRect(
                    QRect(static_cast<int>(tx), static_cast<int>(ty), static_cast<int>(validW), static_cast<int>(validH)),
                    rgbaTile.data(),
                    rgbaTileStride);
            }
        }
        return true;
    }

    const tmsize_t scanlineBytes = TIFFScanlineSize(tif);
    if (scanlineBytes <= 0) {
        return false;
    }

    std::vector<std::uint8_t> rawLine(static_cast<std::size_t>(scanlineBytes));
    constexpr uint32_t kBandHeight = static_cast<uint32_t>(core::kTileSize);
    const int bandStride = static_cast<int>(width * 4U);
    std::vector<std::uint8_t> bandRgba(static_cast<std::size_t>(width) * kBandHeight * 4U);

    for (uint32_t yBase = 0; yBase < height; yBase += kBandHeight) {
        const uint32_t bandH = std::min(kBandHeight, height - yBase);
        for (uint32_t row = 0; row < bandH; ++row) {
            if (TIFFReadScanline(tif, rawLine.data(), yBase + row, 0) < 0) {
                return false;
            }
            dispatchRow(
                rawLine.data(),
                bandRgba.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(bandStride),
                width);
        }
        dstDevice.writeRect(
            QRect(0, static_cast<int>(yBase), static_cast<int>(width), static_cast<int>(bandH)),
            bandRgba.data(),
            bandStride);
    }

    return true;
}

bool decodeFallbackRgba(TIFF* tif, uint32_t width, uint32_t height, QImage& outImage)
{
    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (pixelCount == 0) {
        return false;
    }

    std::vector<uint32_t> raster(pixelCount);
    if (!TIFFReadRGBAImageOriented(tif, width, height, raster.data(), ORIENTATION_TOPLEFT, 0)) {
        return false;
    }

    QImage result(static_cast<int>(width), static_cast<int>(height), QImage::Format_RGBA8888_Premultiplied);
    if (result.isNull()) {
        return false;
    }

    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t* srcRow = raster.data() + static_cast<std::size_t>(y) * width;
        std::uint8_t* dstRow = result.scanLine(static_cast<int>(y));
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t abgr = srcRow[x];
            const std::uint8_t r = static_cast<std::uint8_t>(TIFFGetR(abgr));
            const std::uint8_t g = static_cast<std::uint8_t>(TIFFGetG(abgr));
            const std::uint8_t b = static_cast<std::uint8_t>(TIFFGetB(abgr));
            const std::uint8_t a = static_cast<std::uint8_t>(TIFFGetA(abgr));

            std::uint8_t* out = dstRow + static_cast<std::size_t>(x) * 4;
            if (a < 255) {
                out[0] = premulByte(r, a);
                out[1] = premulByte(g, a);
                out[2] = premulByte(b, a);
            } else {
                out[0] = r;
                out[1] = g;
                out[2] = b;
            }
            out[3] = a;
        }
    }

    outImage = std::move(result);
    return true;
}

} // namespace

bool TiffCodec::isTiffPath(const QString& filePath)
{
    const QString ext = QFileInfo(filePath).suffix().toLower();
    return ext == QStringLiteral("tif") || ext == QStringLiteral("tiff");
}

bool TiffCodec::isTiffSignature(const QString& filePath)
{
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray head = f.read(4);
    if (head.size() < 4) {
        return false;
    }
    const auto b0 = static_cast<std::uint8_t>(head[0]);
    const auto b1 = static_cast<std::uint8_t>(head[1]);
    const auto b2 = static_cast<std::uint8_t>(head[2]);
    const auto b3 = static_cast<std::uint8_t>(head[3]);

    // Classic TIFF (42) 与 BigTIFF (43)，小端 II 或大端 MM
    const bool littleEndian = (b0 == 'I' && b1 == 'I' && ((b2 == 42 && b3 == 0) || (b2 == 43 && b3 == 0)));
    const bool bigEndian = (b0 == 'M' && b1 == 'M' && ((b2 == 0 && b3 == 42) || (b2 == 0 && b3 == 43)));
    return littleEndian || bigEndian;
}

TiffLoadResult TiffCodec::load(const QString& filePath, int pageIndex)
{
    TiffLoadResult res;

    TiffHandle handle(openTiffUnicode(filePath, "r"));
    if (!handle.ptr) {
        res.errorMessage = g_lastTiffError.isEmpty()
            ? QStringLiteral("无法打开 TIFF 文件：%1").arg(filePath)
            : g_lastTiffError;
        return res;
    }

    TIFF* tif = handle.ptr;
    res.metadata.pageCount = std::max(1, static_cast<int>(TIFFNumberOfDirectories(tif)));

    if (pageIndex > 0) {
        if (!TIFFSetDirectory(tif, static_cast<tdir_t>(pageIndex))) {
            res.errorMessage = QStringLiteral("无法定位到 TIFF 第 %1 页").arg(pageIndex + 1);
            return res;
        }
    }

    uint32_t width = 0;
    uint32_t height = 0;
    if (!TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width) || !TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height)
        || width == 0 || height == 0) {
        res.errorMessage = QStringLiteral("无效的 TIFF 图像尺寸");
        return res;
    }

    uint16_t bitsPerSample = 8;
    uint16_t samplesPerPixel = 1;
    uint16_t photometric = PHOTOMETRIC_RGB;
    uint16_t sampleFormat = SAMPLEFORMAT_UINT;
    uint16_t planarConfig = PLANARCONFIG_CONTIG;
    uint16_t orientation = ORIENTATION_TOPLEFT;

    TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bitsPerSample);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
    TIFFGetField(tif, TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &sampleFormat);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PLANARCONFIG, &planarConfig);
    TIFFGetFieldDefaulted(tif, TIFFTAG_ORIENTATION, &orientation);

    float resX = 0.0f;
    float resY = 0.0f;
    uint16_t resUnit = RESUNIT_INCH;
    TIFFGetFieldDefaulted(tif, TIFFTAG_RESOLUTIONUNIT, &resUnit);
    if (TIFFGetField(tif, TIFFTAG_XRESOLUTION, &resX) && resX > 0.0f) {
        res.metadata.dpiX = (resUnit == RESUNIT_CENTIMETER) ? (static_cast<double>(resX) * 2.54) : static_cast<double>(resX);
    }
    if (TIFFGetField(tif, TIFFTAG_YRESOLUTION, &resY) && resY > 0.0f) {
        res.metadata.dpiY = (resUnit == RESUNIT_CENTIMETER) ? (static_cast<double>(resY) * 2.54) : static_cast<double>(resY);
    }

    res.metadata.width = static_cast<int>(width);
    res.metadata.height = static_cast<int>(height);
    res.metadata.bitsPerSample = static_cast<int>(bitsPerSample);
    res.metadata.samplesPerPixel = static_cast<int>(samplesPerPixel);
    res.metadata.isTiled = (TIFFIsTiled(tif) != 0);
    res.metadata.isCmyk = (photometric == PHOTOMETRIC_SEPARATED);

    QImage decoded;
    bool ok = decodeDirectHighPrecision(
        tif, width, height, bitsPerSample, samplesPerPixel, photometric, sampleFormat, planarConfig, orientation, decoded);

    if (!ok) {
        g_lastTiffError.clear();
        ok = decodeFallbackRgba(tif, width, height, decoded);
    }

    if (!ok || decoded.isNull()) {
        res.errorMessage = g_lastTiffError.isEmpty()
            ? QStringLiteral("TIFF 图像解码失败（不支持的压缩或像素格式）")
            : g_lastTiffError;
        return res;
    }

    res.metadata.width = decoded.width();
    res.metadata.height = decoded.height();
    res.image = std::move(decoded);
    res.ok = true;
    return res;
}

TiffDeviceLoadResult TiffCodec::loadToDevice(const QString& filePath, int pageIndex)
{
    TiffDeviceLoadResult res;

    TiffHandle handle(openTiffUnicode(filePath, "r"));
    if (!handle.ptr) {
        res.errorMessage = g_lastTiffError.isEmpty()
            ? QStringLiteral("无法打开 TIFF 文件：%1").arg(filePath)
            : g_lastTiffError;
        return res;
    }

    TIFF* tif = handle.ptr;
    res.metadata.pageCount = std::max(1, static_cast<int>(TIFFNumberOfDirectories(tif)));

    if (pageIndex > 0) {
        if (!TIFFSetDirectory(tif, static_cast<tdir_t>(pageIndex))) {
            res.errorMessage = QStringLiteral("无法定位到 TIFF 第 %1 页").arg(pageIndex + 1);
            return res;
        }
    }

    uint32_t width = 0;
    uint32_t height = 0;
    if (!TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width) || !TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height)
        || width == 0 || height == 0) {
        res.errorMessage = QStringLiteral("无效的 TIFF 图像尺寸");
        return res;
    }

    uint16_t bitsPerSample = 8;
    uint16_t samplesPerPixel = 1;
    uint16_t photometric = PHOTOMETRIC_RGB;
    uint16_t sampleFormat = SAMPLEFORMAT_UINT;
    uint16_t planarConfig = PLANARCONFIG_CONTIG;
    uint16_t orientation = ORIENTATION_TOPLEFT;

    TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bitsPerSample);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
    TIFFGetField(tif, TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &sampleFormat);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PLANARCONFIG, &planarConfig);
    TIFFGetFieldDefaulted(tif, TIFFTAG_ORIENTATION, &orientation);

    float resX = 0.0f;
    float resY = 0.0f;
    uint16_t resUnit = RESUNIT_INCH;
    TIFFGetFieldDefaulted(tif, TIFFTAG_RESOLUTIONUNIT, &resUnit);
    if (TIFFGetField(tif, TIFFTAG_XRESOLUTION, &resX) && resX > 0.0f) {
        res.metadata.dpiX = (resUnit == RESUNIT_CENTIMETER) ? (static_cast<double>(resX) * 2.54) : static_cast<double>(resX);
    }
    if (TIFFGetField(tif, TIFFTAG_YRESOLUTION, &resY) && resY > 0.0f) {
        res.metadata.dpiY = (resUnit == RESUNIT_CENTIMETER) ? (static_cast<double>(resY) * 2.54) : static_cast<double>(resY);
    }

    res.metadata.width = static_cast<int>(width);
    res.metadata.height = static_cast<int>(height);
    res.metadata.bitsPerSample = static_cast<int>(bitsPerSample);
    res.metadata.samplesPerPixel = static_cast<int>(samplesPerPixel);
    res.metadata.isTiled = (TIFFIsTiled(tif) != 0);
    res.metadata.isCmyk = (photometric == PHOTOMETRIC_SEPARATED);

    auto device = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    if (decodeDirectToPaintDevice(
            tif, width, height, bitsPerSample, samplesPerPixel, photometric, sampleFormat, planarConfig, orientation, *device)) {
        res.imageSize = QSize(static_cast<int>(width), static_cast<int>(height));
        res.device = std::move(device);
        res.ok = true;
        return res;
    }

    // 兜底：对于非标准旋转或 YCbCr/Palette 等格式回退至常规解码再写入分块
    QImage fallbackImg;
    g_lastTiffError.clear();
    bool ok = decodeDirectHighPrecision(
        tif, width, height, bitsPerSample, samplesPerPixel, photometric, sampleFormat, planarConfig, orientation, fallbackImg);
    if (!ok) {
        g_lastTiffError.clear();
        ok = decodeFallbackRgba(tif, width, height, fallbackImg);
    }
    if (!ok || fallbackImg.isNull()) {
        res.errorMessage = g_lastTiffError.isEmpty()
            ? QStringLiteral("TIFF 图像解码失败（不支持的压缩或像素格式）")
            : g_lastTiffError;
        return res;
    }

    device->copyFromPixels(
        fallbackImg.width(),
        fallbackImg.height(),
        fallbackImg.constBits(),
        static_cast<int>(fallbackImg.bytesPerLine()));
    res.metadata.width = fallbackImg.width();
    res.metadata.height = fallbackImg.height();
    res.imageSize = fallbackImg.size();
    res.device = std::move(device);
    res.ok = true;
    return res;
}

namespace {

QString makeAtomicTempPath(const QString& targetPath)
{
    static std::atomic<std::uint64_t> s_seq{1};
    const std::uint64_t id = s_seq.fetch_add(1, std::memory_order_relaxed);
    const QFileInfo fi(targetPath);
    return QDir(fi.absolutePath()).filePath(
        QStringLiteral(".%1.yh_tmp_%2_%3")
            .arg(fi.fileName())
            .arg(QCoreApplication::applicationPid())
            .arg(id));
}

bool atomicReplaceFile(const QString& tempPath, const QString& targetPath, QString* errorOut)
{
#ifdef _WIN32
    const std::wstring src = QDir::toNativeSeparators(tempPath).toStdWString();
    const std::wstring dst = QDir::toNativeSeparators(targetPath).toStdWString();
    if (!MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        QFile::remove(tempPath);
        if (errorOut) {
            *errorOut = QStringLiteral("无法替换目标文件（错误码 %1）：%2")
                .arg(static_cast<unsigned long>(code))
                .arg(targetPath);
        }
        return false;
    }
    return true;
#else
    if (QFile::exists(targetPath) && !QFile::remove(targetPath)) {
        QFile::remove(tempPath);
        if (errorOut) {
            *errorOut = QStringLiteral("无法覆盖已有目标文件：%1").arg(targetPath);
        }
        return false;
    }
    if (!QFile::rename(tempPath, targetPath)) {
        QFile::remove(tempPath);
        if (errorOut) {
            *errorOut = QStringLiteral("重命名临时文件失败：%1").arg(targetPath);
        }
        return false;
    }
    return true;
#endif
}

} // namespace

bool TiffCodec::saveStreamed(
    int width,
    int height,
    const QString& filePath,
    const TiffSaveOptions& options,
    const TiffBandProvider& bandProvider,
    QString* errorOut,
    const TiffProgressFn& onProgress,
    const std::atomic<bool>* cancelFlag)
{
    if (width <= 0 || height <= 0 || !bandProvider || filePath.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("无效的 TIFF 导出参数。");
        }
        return false;
    }

    const uint16_t channels = options.preserveAlpha ? 4U : 3U;
    const std::uint64_t rawBytes =
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * static_cast<std::uint64_t>(channels);
    constexpr std::uint64_t kBigTiffThreshold = 3500ULL * 1024ULL * 1024ULL;
    const bool useBigTiff = options.forceBigTiff || (options.bigTiffAuto && rawBytes >= kBigTiffThreshold);

    const QString tempPath = makeAtomicTempPath(filePath);
    {
        TiffHandle handle(openTiffUnicode(tempPath, useBigTiff ? "w8" : "w"));
        if (!handle.ptr) {
            QFile::remove(tempPath);
            if (errorOut) {
                *errorOut = g_lastTiffError.isEmpty()
                    ? QStringLiteral("无法创建 TIFF 文件：%1").arg(filePath)
                    : g_lastTiffError;
            }
            return false;
        }

        TIFF* tif = handle.ptr;
        const uint32_t w = static_cast<uint32_t>(width);
        const uint32_t h = static_cast<uint32_t>(height);
        const uint32_t bandHeightMax = std::max<uint32_t>(1U, std::min<uint32_t>(h, 64U));

        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, w);
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, h);
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, channels);
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
        TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
        if (options.preserveAlpha) {
            const uint16_t extraSample = EXTRASAMPLE_UNASSALPHA;
            TIFFSetField(tif, TIFFTAG_EXTRASAMPLES, 1, &extraSample);
        }

        switch (options.compression) {
        case TiffCompression::Lzw:
            TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_LZW);
            TIFFSetField(tif, TIFFTAG_PREDICTOR, PREDICTOR_HORIZONTAL);
            break;
        case TiffCompression::Deflate:
            TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_ADOBE_DEFLATE);
            TIFFSetField(tif, TIFFTAG_PREDICTOR, PREDICTOR_HORIZONTAL);
            TIFFSetField(tif, TIFFTAG_ZIPQUALITY, 6);
            break;
        case TiffCompression::None:
            TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_NONE);
            break;
        }

        TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, bandHeightMax);
        if (options.dpi > 0.0) {
            TIFFSetField(tif, TIFFTAG_RESOLUTIONUNIT, RESUNIT_INCH);
            TIFFSetField(tif, TIFFTAG_XRESOLUTION, static_cast<float>(options.dpi));
            TIFFSetField(tif, TIFFTAG_YRESOLUTION, static_cast<float>(options.dpi));
        }

        const int stride = width * static_cast<int>(channels);
        std::vector<std::uint8_t> bandBuf(
            static_cast<std::size_t>(stride) * static_cast<std::size_t>(bandHeightMax));

        int lastReportedPct = -1;
        for (int yBase = 0; yBase < height; yBase += static_cast<int>(bandHeightMax)) {
            if (cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
                handle.ptr = nullptr;
                TIFFClose(tif);
                QFile::remove(tempPath);
                if (errorOut) {
                    *errorOut = QStringLiteral("导出已取消。");
                }
                return false;
            }

            const int curBandH = std::min(static_cast<int>(bandHeightMax), height - yBase);
            if (!bandProvider(yBase, curBandH, bandBuf.data(), stride)) {
                handle.ptr = nullptr;
                TIFFClose(tif);
                QFile::remove(tempPath);
                if (errorOut && errorOut->isEmpty()) {
                    *errorOut = QStringLiteral("合成导出像素带失败。");
                }
                return false;
            }

            for (int row = 0; row < curBandH; ++row) {
                std::uint8_t* rowPtr = bandBuf.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(stride);
                if (TIFFWriteScanline(tif, rowPtr, static_cast<uint32_t>(yBase + row), 0) < 0) {
                    handle.ptr = nullptr;
                    TIFFClose(tif);
                    QFile::remove(tempPath);
                    if (errorOut) {
                        *errorOut = g_lastTiffError.isEmpty() ? QStringLiteral("写入 TIFF 扫描行失败") : g_lastTiffError;
                    }
                    return false;
                }
            }

            if (onProgress) {
                const int pct = std::clamp(
                    static_cast<int>((static_cast<std::int64_t>(yBase + curBandH) * 95LL) / height),
                    0,
                    95);
                if (pct != lastReportedPct) {
                    lastReportedPct = pct;
                    onProgress(pct);
                }
            }
        }

        if (TIFFFlush(tif) != 1) {
            handle.ptr = nullptr;
            TIFFClose(tif);
            QFile::remove(tempPath);
            if (errorOut) {
                *errorOut = g_lastTiffError.isEmpty() ? QStringLiteral("刷新 TIFF 目录失败") : g_lastTiffError;
            }
            return false;
        }
    }

    if (!atomicReplaceFile(tempPath, filePath, errorOut)) {
        return false;
    }
    if (onProgress) {
        onProgress(100);
    }
    return true;
}

bool TiffCodec::save(
    const QImage& image,
    const QString& filePath,
    double dpi,
    QString* errorOut,
    const TiffSaveOptions* options)
{
    if (image.isNull()) {
        if (errorOut) {
            *errorOut = QStringLiteral("无法保存空图像到 TIFF");
        }
        return false;
    }

    TiffSaveOptions eff = options ? *options : TiffSaveOptions{};
    eff.dpi = (dpi > 0.0) ? dpi : eff.dpi;
    const QImage src = eff.preserveAlpha
        ? image.convertToFormat(QImage::Format_RGBA8888)
        : image.convertToFormat(QImage::Format_RGB888);
    if (src.isNull()) {
        if (errorOut) {
            *errorOut = QStringLiteral("转换 TIFF 像素格式失败。");
        }
        return false;
    }

    const int rowBytes = src.width() * (eff.preserveAlpha ? 4 : 3);
    return saveStreamed(
        src.width(),
        src.height(),
        filePath,
        eff,
        [&src, rowBytes](int yStart, int bandHeight, std::uint8_t* outPixels, int strideBytes) {
            for (int r = 0; r < bandHeight; ++r) {
                std::memcpy(
                    outPixels + static_cast<std::size_t>(r) * static_cast<std::size_t>(strideBytes),
                    src.constScanLine(yStart + r),
                    static_cast<std::size_t>(rowBytes));
            }
            return true;
        },
        errorOut);
}

} // namespace yh::io
