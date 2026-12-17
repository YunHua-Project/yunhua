#pragma once

#include "algo/AutoColorOps.h"
#include "algo/BlendOps.h"
#include "algo/ColorGradingOps.h"
#include "core/PaintDevice.h"
#include "document/Document.h"
#include "io/TiffCodec.h"

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace yh::io {

enum class ExportImageFormat {
    Tiff = 0,
    Png = 1,
    Jpeg = 2,
    Webp = 3,
    Bmp = 4,
};

enum class ExportRegionScope {
    WholeCanvas = 0,
    SelectionBounds = 1,
    ActiveLayerOnly = 2,
};

struct ImageExportOptions {
    ExportImageFormat format = ExportImageFormat::Tiff;
    ExportRegionScope scope = ExportRegionScope::WholeCanvas;
    QSize outputSize; // 为空时按源导出范围 1:1 原始像素导出
    double dpi = 300.0;
    bool preserveAlpha = true;
    QColor matteColor = Qt::white;
    int quality = 92; // JPEG / WebP 质量 (1..100)
    bool webpLossless = false;
    int pngCompression = 6; // PNG 压缩级别 (0..9)
    TiffCompression tiffCompression = TiffCompression::Lzw;
    bool tiffBigTiff = false;
    bool applyPostEffects = true; // 包含非破坏性自动校色 3D LUT 与调色栈精确求值
};

struct ImageExportStats {
    QSize exportedSize;
    std::uint64_t fileBytes = 0;
    bool usedStreaming = false;
    qint64 elapsedMs = 0;
};

using ExportProgressFn = std::function<void(int percent, const QString& stageText)>;

// O(1) Copy-on-Write 不可变图像导出快照：
// - UI 线程毫秒级捕获，与后续编辑完全隔离
// - 后台线程按 64px 水平带并行合成，1GB+ TIFF 导出峰值内存 < 32MB
struct ImageExportSnapshot {
    struct LayerSlice {
        std::shared_ptr<const core::PaintDevice> device;
        QPoint offset{0, 0};
        float opacity = 1.0f;
        algo::BlendMode blendMode = algo::BlendMode::Normal;
    };

    struct GroupSlice {
        bool passThrough = true;
        float opacity = 1.0f;
        algo::BlendMode blendMode = algo::BlendMode::Normal;
        std::vector<LayerSlice> layers;
    };

    QSize canvasSize;
    QRect sourceRect;
    double documentDpi = 300.0;
    ExportRegionScope scope = ExportRegionScope::WholeCanvas;
    std::vector<GroupSlice> groups;
    std::shared_ptr<const core::PaintDevice> selectionMask; // 仅 SelectionBounds 模式非空
    doc::AutoColorPreviewState autoColorPreview;
    algo::ColorGradingStack colorGradingStack;
    bool hasActiveColorGrading = false;
};

class ImageExportService {
public:
    static ExportImageFormat formatFromFilePath(
        const QString& filePath,
        ExportImageFormat fallback = ExportImageFormat::Tiff);
    static QString defaultExtension(ExportImageFormat format);
    static QString formatDisplayName(ExportImageFormat format);
    static QString fileDialogFilterForFormat(ExportImageFormat format);
    static bool formatSupportsAlpha(ExportImageFormat format) noexcept;
    static QString ensureMatchingExtension(const QString& filePath, ExportImageFormat format);

    // O(1) 捕获文档不可变 COW 导出快照（UI 线程调用）
    static ImageExportSnapshot captureSnapshot(
        const doc::Document& document,
        ExportRegionScope scope = ExportRegionScope::WholeCanvas);

    // 利用 Mipmap 快速生成对话框预览缩略图（RGBA8_Premultiplied，耗时 < 15ms）
    static QImage renderPreviewThumbnail(
        const doc::Document& document,
        ExportRegionScope scope,
        bool applyPostEffects,
        int maxEdge = 320);

    // 线程安全后台导出（支持流式 TIFF/BigTIFF、PNG/JPEG/WebP/BMP、透明铺底、DPI 保留、原子落盘与取消）
    static bool exportSnapshot(
        const ImageExportSnapshot& snapshot,
        const QString& filePath,
        const ImageExportOptions& options,
        QString* errorOut = nullptr,
        ImageExportStats* statsOut = nullptr,
        const ExportProgressFn& onProgress = {},
        const std::atomic<bool>* cancelFlag = nullptr);

    // 便捷同步导出入口
    static bool exportDocument(
        const doc::Document& document,
        const QString& filePath,
        const ImageExportOptions& options,
        QString* errorOut = nullptr,
        ImageExportStats* statsOut = nullptr,
        const ExportProgressFn& onProgress = {},
        const std::atomic<bool>* cancelFlag = nullptr);

    // 将预乘 RGBA8 像素行无损转为直通 RGBA8 或按指定底色铺底的 RGB8
    static void unpremultiplyRowToRgba8(
        const std::uint8_t* srcPremul,
        std::uint8_t* dstStraightRgba,
        int pixelCount) noexcept;

    static void flattenPremulRowToRgb8(
        const std::uint8_t* srcPremul,
        std::uint8_t* dstRgb,
        int pixelCount,
        const QColor& matteColor) noexcept;
};

} // namespace yh::io
