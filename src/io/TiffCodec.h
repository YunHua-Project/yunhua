#pragma once

#include "core/PaintDevice.h"

#include <QImage>
#include <QSize>
#include <QString>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

namespace yh::io {

enum class TiffCompression {
    Lzw = 0,
    Deflate = 1,
    None = 2,
};

struct TiffSaveOptions {
    TiffCompression compression = TiffCompression::Lzw;
    bool preserveAlpha = true; // false 时输出 3 通道 RGB (减小 25% 体积)
    bool bigTiffAuto = true;   // 超过 3.5 GiB 自动切换 64-bit BigTIFF
    bool forceBigTiff = false;
    double dpi = 300.0;
};

using TiffBandProvider = std::function<bool(
    int yStart,
    int bandHeight,
    std::uint8_t* outStraightPixels,
    int strideBytes)>;
using TiffProgressFn = std::function<void(int percent)>;

struct TiffMetadata {
    int width = 0;
    int height = 0;
    int bitsPerSample = 8;
    int samplesPerPixel = 0;
    int pageCount = 1;
    double dpiX = 300.0;
    double dpiY = 300.0;
    bool isTiled = false;
    bool isCmyk = false;
};

struct TiffLoadResult {
    bool ok = false;
    QImage image; // 统一输出 Format_RGBA8888_Premultiplied
    TiffMetadata metadata;
    QString errorMessage;
};

struct TiffDeviceLoadResult {
    bool ok = false;
    QSize imageSize;
    std::shared_ptr<core::PaintDevice> device;
    TiffMetadata metadata;
    QString errorMessage;
};

// 基于 libtiff 的专业级 TIFF 编解码器：
// - Windows 强制使用 TIFFOpenW，完整支持中文及任意 Unicode 路径
// - 支持 8-bit / 16-bit / 32-bit 浮点、灰度 / RGB / RGBA / CMYK / Palette / YCbCr
// - 支持 Striped & Tiled、LZW / Deflate / PackBits / JPEG / 无压缩、BigTIFF 与多页 TIFF
// - 正确处理 Associated(预乘) / Unassociated(直通) Alpha、EXIF 方向与 DPI 元数据
// - 静默屏蔽未知 Photoshop 私有标签警告，杜绝 Windows 下默认 MessageBox 弹窗
class TiffCodec {
public:
    static bool isTiffPath(const QString& filePath);
    static bool isTiffSignature(const QString& filePath);

    static TiffLoadResult load(const QString& filePath, int pageIndex = 0);
    // 流式直写 64x64 分块解码（1GB+ 大图免除整张中间 QImage 拷贝，显著降低峰值内存）
    static TiffDeviceLoadResult loadToDevice(const QString& filePath, int pageIndex = 0);
    // 流式按带写入 TIFF（支持 LZW/Deflate/无压缩、RGB/RGBA、BigTIFF、原子替换与取消，1GB+ 峰值内存 < 16MB）
    static bool saveStreamed(
        int width,
        int height,
        const QString& filePath,
        const TiffSaveOptions& options,
        const TiffBandProvider& bandProvider,
        QString* errorOut = nullptr,
        const TiffProgressFn& onProgress = {},
        const std::atomic<bool>* cancelFlag = nullptr);

    static bool save(
        const QImage& image,
        const QString& filePath,
        double dpi = 300.0,
        QString* errorOut = nullptr,
        const TiffSaveOptions* options = nullptr);
};

} // namespace yh::io
