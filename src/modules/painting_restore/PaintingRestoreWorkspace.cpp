#include "modules/painting_restore/PaintingRestoreWorkspace.h"

#include "ai/OnlineApiRestorationProvider.h"
#include "ai/OnlineApiRestorePromptProvider.h"
#include "algo/HdRestoreOps.h"
#include "algo/HealingOps.h"
#include "algo/matting/AiMattingRuntime.h"
#include "algo/matting/AlphaMattingOps.h"
#include "core/AppSettings.h"
#include "core/PaintDevice.h"
#include "core/TiledPyramid.h"
#include "document/Document.h"
#include "editor_kit/ColorService.h"
#include "editor_kit/canvas/CanvasViewport.h"
#include "editor_kit/canvas/ViewportTransform.h"
#include "editor_kit/tools/AiMattingTool.h"
#include "editor_kit/tools/AiRestoreTool.h"
#include "editor_kit/tools/AutoColorTool.h"
#include "editor_kit/tools/BuiltinTools.h"
#include "editor_kit/tools/CloneStampTool.h"
#include "editor_kit/tools/CropTool.h"
#include "editor_kit/tools/HdRestoreTool.h"
#include "editor_kit/tools/LassoTool.h"
#include "editor_kit/tools/MoveTool.h"
#include "editor_kit/tools/SpotHealingTool.h"
#include "editor_kit/tools/ToolManager.h"
#include "editor_kit/widgets/CanvasSizeDialog.h"
#include "editor_kit/widgets/ColorRangeDialog.h"
#include "editor_kit/widgets/ExportImageDialog.h"
#include "editor_kit/widgets/GroupLayerStripWidget.h"
#include "editor_kit/widgets/HsvColorWheelWidget.h"
#include "editor_kit/widgets/PropertyInspectorPanel.h"
#include "editor_kit/widgets/ReferenceColorCardDialog.h"
#include "io/ImageCodecService.h"
#include "io/ProjectSerializer.h"
#include "modules/painting_restore/OriginalPaintingSceneAdapter.h"

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImage>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <thread>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace yh::mod {

namespace {

// 按火山方舟豆包 Seedream 5.5 原生像素范围 [921,600 (1K) .. 8,294,400 (3K)] 推导保比例尺寸：
// 若原 ROI 已位于合法区间内，直接 1:1 零缩放提交，避免不必要的重采样模糊；
// 仅当小于最小像素或超过 3K 上限时才按等比对齐至 16 的倍数。
QSize computeSeedreamApiImageSize(const QSize& roiSize)
{
    const int rawW = std::max(1, roiSize.width());
    const int rawH = std::max(1, roiSize.height());
    const double rawRatio = static_cast<double>(rawW) / static_cast<double>(rawH);
    const std::int64_t rawArea = static_cast<std::int64_t>(rawW) * static_cast<std::int64_t>(rawH);

    constexpr std::int64_t kSeedreamMinPixels = 921600LL;
    constexpr std::int64_t kSeedreamMaxPixels = 8294400LL; // 3K (2880 x 2880)
    constexpr double kTargetMinArea = 1048576.0;           // 1024 * 1024
    constexpr double kTargetMaxArea = 8294400.0;           // 2880 * 2880

    if (rawArea >= kSeedreamMinPixels && rawArea <= kSeedreamMaxPixels
        && rawRatio >= (1.0 / 16.0) && rawRatio <= 16.0
        && (rawW % 16) == 0 && (rawH % 16) == 0) {
        return QSize(rawW, rawH);
    }

    double w = static_cast<double>(rawW);
    double h = static_cast<double>(rawH);
    if (rawRatio > 16.0) {
        w = h * 16.0;
    } else if (rawRatio < (1.0 / 16.0)) {
        h = w * 16.0;
    }

    const double area = w * h;
    double scale = 1.0;
    if (area < kTargetMinArea) {
        scale = std::sqrt(kTargetMinArea / area);
    } else if (area > kTargetMaxArea) {
        scale = std::sqrt(kTargetMaxArea / area);
    }

    int aw = std::max(64, static_cast<int>(std::lround((w * scale) / 16.0)) * 16);
    int ah = std::max(64, static_cast<int>(std::lround((h * scale) / 16.0)) * 16);
    while (static_cast<std::int64_t>(aw) * static_cast<std::int64_t>(ah) < kSeedreamMinPixels) {
        if (aw <= ah) {
            aw += 16;
        } else {
            ah += 16;
        }
    }
    while (static_cast<std::int64_t>(aw) * static_cast<std::int64_t>(ah) > kSeedreamMaxPixels && aw > 64 && ah > 64) {
        if (aw >= ah) {
            aw -= 16;
        } else {
            ah -= 16;
        }
    }
    return QSize(aw, ah);
}

// 使用 OpenCV Lanczos4 (放大保边) / Area (缩小抗锯齿) 执行高保真缩放，避免 Qt::SmoothTransformation 放大发糊
QImage resizeImageHighQuality(const QImage& src, const QSize& dstSize)
{
    if (src.isNull() || !dstSize.isValid() || dstSize.isEmpty()) {
        return {};
    }
    QImage srcPremul = (src.format() == QImage::Format_RGBA8888_Premultiplied)
        ? src
        : src.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (srcPremul.size() == dstSize) {
        return srcPremul;
    }
    QImage dst(dstSize, QImage::Format_RGBA8888_Premultiplied);
    if (!algo::resizeRgba8Premul(
            srcPremul.constBits(),
            srcPremul.width(),
            srcPremul.height(),
            srcPremul.bytesPerLine(),
            dstSize.width(),
            dstSize.height(),
            dst.bits(),
            dst.bytesPerLine())) {
        return srcPremul.scaled(dstSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    return dst;
}

// 生成仅供 VL 定位参考的高对比标记图（纯值语义无外部共享状态，可在后台工作线程安全执行）：
// - 框选模式：轻柔青蓝半透明铺底 (22%) + 清晰高亮矩形外框，保留 100% 原始破损纹理可见度；
// - 涂抹模式：O(W*H) 可分离两遍膨胀快速绘制 2..4px 外围亮青蓝轮廓 + 34% 半透明高亮。
QImage buildVlTargetHighlightImage(
    const QImage& cleanApiImg,
    const std::vector<std::uint8_t>& maskAlpha8,
    const QRect& roiRect,
    const QRect& targetBoundsCanvas,
    bool isBoxMode)
{
    if (cleanApiImg.isNull() || roiRect.isEmpty()) {
        return {};
    }

    QImage marked = cleanApiImg.convertToFormat(QImage::Format_RGB888);
    const int w = marked.width();
    const int h = marked.height();
    const int strokePx = std::clamp(std::min(w, h) / 360, 2, 4);

    if (isBoxMode) {
        const QRect local = targetBoundsCanvas.intersected(roiRect).translated(-roiRect.topLeft());
        if (local.isEmpty()) {
            return marked;
        }
        const double sx = static_cast<double>(w) / static_cast<double>(std::max(1, roiRect.width()));
        const double sy = static_cast<double>(h) / static_cast<double>(std::max(1, roiRect.height()));
        const QRectF boxF(
            local.left() * sx,
            local.top() * sy,
            local.width() * sx,
            local.height() * sy);

        QPainter p(&marked);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.fillRect(boxF, QColor(0, 224, 255, 52));
        p.setPen(QPen(QColor(0, 0, 0, 210), strokePx + 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(boxF);
        p.setPen(QPen(QColor(0, 232, 255), strokePx));
        p.drawRect(boxF);
        return marked;
    }

    const int roiW = roiRect.width();
    const int roiH = roiRect.height();
    if (maskAlpha8.size() < static_cast<std::size_t>(roiW) * static_cast<std::size_t>(roiH)) {
        return marked;
    }

    QImage maskNative(roiW, roiH, QImage::Format_Grayscale8);
    for (int y = 0; y < roiH; ++y) {
        std::memcpy(
            maskNative.scanLine(y),
            maskAlpha8.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(roiW),
            static_cast<std::size_t>(roiW));
    }

    const QImage maskApi = (maskNative.size() == cleanApiImg.size())
        ? maskNative
        : maskNative.scaled(cleanApiImg.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    const std::size_t total = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    std::vector<std::uint8_t> inside(total, 0);
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* mRow = maskApi.constScanLine(y);
        std::uint8_t* iRow = inside.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
        for (int x = 0; x < w; ++x) {
            if (mRow[x] > 0) {
                iRow[x] = 1;
            }
        }
    }

    // O(W*H) 可分离两遍滑动膨胀，毫秒级构建外围 strokePx 像素轮廓
    std::vector<std::uint8_t> dilH(total, 0);
    std::vector<std::uint8_t> dilV(total, 0);
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* iRow = inside.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
        std::uint8_t* hRow = dilH.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
        int acc = 0;
        for (int x = 0; x <= std::min(w - 1, strokePx); ++x) {
            acc += iRow[x];
        }
        for (int x = 0; x < w; ++x) {
            hRow[x] = (acc > 0) ? 1 : 0;
            const int addX = x + strokePx + 1;
            if (addX < w) acc += iRow[addX];
            const int remX = x - strokePx;
            if (remX >= 0) acc -= iRow[remX];
        }
    }
    for (int x = 0; x < w; ++x) {
        int acc = 0;
        for (int y = 0; y <= std::min(h - 1, strokePx); ++y) {
            acc += dilH[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
        }
        for (int y = 0; y < h; ++y) {
            dilV[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] = (acc > 0) ? 1 : 0;
            const int addY = y + strokePx + 1;
            if (addY < h) acc += dilH[static_cast<std::size_t>(addY) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
            const int remY = y - strokePx;
            if (remY >= 0) acc -= dilH[static_cast<std::size_t>(remY) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
        }
    }

    for (int y = 0; y < h; ++y) {
        std::uint8_t* rgbRow = marked.scanLine(y);
        const std::uint8_t* mRow = maskApi.constScanLine(y);
        const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = rowOff + static_cast<std::size_t>(x);
            if (inside[idx] != 0) {
                const float alpha = 0.34f * std::max(0.25f, static_cast<float>(mRow[x]) / 255.0f);
                const float invA = 1.0f - alpha;
                rgbRow[x * 3 + 0] = static_cast<std::uint8_t>(std::lround(rgbRow[x * 3 + 0] * invA + 0.0f * alpha));
                rgbRow[x * 3 + 1] = static_cast<std::uint8_t>(std::lround(rgbRow[x * 3 + 1] * invA + 226.0f * alpha));
                rgbRow[x * 3 + 2] = static_cast<std::uint8_t>(std::lround(rgbRow[x * 3 + 2] * invA + 255.0f * alpha));
            } else if (dilV[idx] != 0) {
                rgbRow[x * 3 + 0] = 0;
                rgbRow[x * 3 + 1] = 232;
                rgbRow[x * 3 + 2] = 255;
            }
        }
    }
    return marked;
}

struct MediumContextMipSnapshot {
    QRect ctxRectCanvas;
    QSize mipImageSize;
    std::vector<std::uint8_t> pixelsRgba8Premul;
};

// 主线程极速快照：从高层 Mipmap 提取 1GB TIF 友好的中景上下文原始缓冲（不触碰 Level 0）
MediumContextMipSnapshot captureMediumContextMipSnapshot(
    const doc::Document& doc,
    const QRect& roiCanvasRect)
{
    MediumContextMipSnapshot out;
    const QSize canvasSize = doc.canvasSize();
    const QRect ctxRect = editor::AiRestoreTool::computeMediumContextRoi(roiCanvasRect, canvasSize);
    if (ctxRect.isEmpty()) {
        return out;
    }

    constexpr double kMaxCtxSide = 768.0;
    const double targetScale = std::min(1.0, kMaxCtxSide / static_cast<double>(std::max(ctxRect.width(), ctxRect.height())));

    std::size_t mipLevel = doc::DocumentProjection::chooseMipLevel(canvasSize, targetScale);
    for (const auto& group : doc.groups()) {
        if (!group || !group->isVisible()) {
            continue;
        }
        for (const auto& child : group->children()) {
            if (child && child->isVisible() && child->type() == doc::LayerType::Raster && child->hasVisualContent()) {
                const auto* raster = static_cast<const doc::RasterLayer*>(child.get());
                const std::size_t maxLvl = raster->pyramid()->levelCount() > 0
                    ? raster->pyramid()->levelCount() - 1
                    : 0;
                mipLevel = std::min(mipLevel, maxLvl);
            }
        }
    }

    const QSize lvlSize = doc::DocumentProjection::levelSizeForCanvas(canvasSize, mipLevel);
    const double scale = 1.0 / static_cast<double>(1ULL << std::min<std::size_t>(mipLevel, 16));
    const int lx0 = std::clamp(static_cast<int>(std::floor(ctxRect.left() * scale)), 0, std::max(0, lvlSize.width() - 1));
    const int ly0 = std::clamp(static_cast<int>(std::floor(ctxRect.top() * scale)), 0, std::max(0, lvlSize.height() - 1));
    const int lx1 = std::clamp(static_cast<int>(std::ceil((ctxRect.right() + 1) * scale)) - 1, lx0, std::max(0, lvlSize.width() - 1));
    const int ly1 = std::clamp(static_cast<int>(std::ceil((ctxRect.bottom() + 1) * scale)) - 1, ly0, std::max(0, lvlSize.height() - 1));

    doc::CompositeBuffer ctxComp = doc.projection()->compositeLevelRegion(
        doc,
        mipLevel,
        QRect(QPoint(lx0, ly0), QPoint(lx1, ly1)),
        /*applyPostEffects=*/false,
        /*exactColorGrading=*/false);
    if (ctxComp.isEmpty()) {
        return out;
    }

    out.ctxRectCanvas = ctxRect;
    out.mipImageSize = QSize(ctxComp.width(), ctxComp.height());
    out.pixelsRgba8Premul = std::move(ctxComp.pixels);
    return out;
}

// 后台工作线程执行：将中景 Mipmap 快照缩放到 <= 768px 并叠加 ROI 蓝框
QImage renderMediumContextThumbnailFromSnapshot(
    const MediumContextMipSnapshot& snap,
    const QRect& roiCanvasRect,
    QRect* outNormRoiBox1000)
{
    if (snap.ctxRectCanvas.isEmpty() || snap.mipImageSize.isEmpty() || snap.pixelsRgba8Premul.empty()) {
        return {};
    }

    constexpr double kMaxCtxSide = 768.0;
    QImage ctxImg(snap.mipImageSize, QImage::Format_RGB888);
    ctxImg.fill(QColor(245, 240, 228));
    {
        const QImage premul(
            snap.pixelsRgba8Premul.data(),
            snap.mipImageSize.width(),
            snap.mipImageSize.height(),
            snap.mipImageSize.width() * 4,
            QImage::Format_RGBA8888_Premultiplied);
        QPainter p(&ctxImg);
        p.drawImage(0, 0, premul);
    }

    const int maxSide = std::max(ctxImg.width(), ctxImg.height());
    if (maxSide > static_cast<int>(kMaxCtxSide)) {
        const double s = kMaxCtxSide / static_cast<double>(maxSide);
        const QSize thumbSize(
            std::max(64, static_cast<int>(std::lround(ctxImg.width() * s))),
            std::max(64, static_cast<int>(std::lround(ctxImg.height() * s))));
        ctxImg = resizeImageHighQuality(ctxImg, thumbSize).convertToFormat(QImage::Format_RGB888);
    }

    const QRect ctxRect = snap.ctxRectCanvas;
    const QRect localRoi = roiCanvasRect.intersected(ctxRect).translated(-ctxRect.topLeft());
    const double sx = static_cast<double>(ctxImg.width()) / static_cast<double>(std::max(1, ctxRect.width()));
    const double sy = static_cast<double>(ctxImg.height()) / static_cast<double>(std::max(1, ctxRect.height()));
    const QRectF roiBoxF(
        localRoi.left() * sx,
        localRoi.top() * sy,
        std::max(6.0, localRoi.width() * sx),
        std::max(6.0, localRoi.height() * sy));

    {
        QPainter p(&ctxImg);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(0, 0, 0, 200), 4.0));
        p.setBrush(Qt::NoBrush);
        p.drawRect(roiBoxF);
        p.setPen(QPen(QColor(0x38, 0xD4, 0xFF), 2.0));
        p.drawRect(roiBoxF);
    }

    if (outNormRoiBox1000) {
        const int cw = std::max(1, ctxRect.width());
        const int ch = std::max(1, ctxRect.height());
        const int x1 = std::clamp(static_cast<int>(std::lround(static_cast<double>(localRoi.left()) * 1000.0 / cw)), 0, 1000);
        const int y1 = std::clamp(static_cast<int>(std::lround(static_cast<double>(localRoi.top()) * 1000.0 / ch)), 0, 1000);
        const int x2 = std::clamp(static_cast<int>(std::lround(static_cast<double>(localRoi.right() + 1) * 1000.0 / cw)), x1 + 1, 1000);
        const int y2 = std::clamp(static_cast<int>(std::lround(static_cast<double>(localRoi.bottom() + 1) * 1000.0 / ch)), y1 + 1, 1000);
        *outNormRoiBox1000 = QRect(QPoint(x1, y1), QPoint(x2, y2));
    }

    return ctxImg;
}

// 返回图宽高比安全适配：若服务端取整返回略微不同宽高比，先居中保比例裁切再高质量重采样，避免拉伸错位
QImage alignReturnedAspectAndResize(const QImage& restoredImg, const QSize& dstSize)
{
    if (restoredImg.isNull() || !dstSize.isValid() || dstSize.isEmpty()) {
        return {};
    }
    QImage cropped = restoredImg;
    const double srcAspect = static_cast<double>(restoredImg.width()) / static_cast<double>(std::max(1, restoredImg.height()));
    const double dstAspect = static_cast<double>(dstSize.width()) / static_cast<double>(std::max(1, dstSize.height()));
    const double relDiff = std::abs(srcAspect - dstAspect) / std::max(1e-6, dstAspect);
    if (relDiff > 0.015) {
        int cropW = restoredImg.width();
        int cropH = restoredImg.height();
        if (srcAspect > dstAspect) {
            cropW = std::clamp(static_cast<int>(std::lround(static_cast<double>(cropH) * dstAspect)), 1, restoredImg.width());
        } else {
            cropH = std::clamp(static_cast<int>(std::lround(static_cast<double>(cropW) / dstAspect)), 1, restoredImg.height());
        }
        const int x0 = (restoredImg.width() - cropW) / 2;
        const int y0 = (restoredImg.height() - cropH) / 2;
        cropped = restoredImg.copy(x0, y0, cropW, cropH);
    }
    return resizeImageHighQuality(cropped, dstSize);
}

// 优先编码无损 PNG；仅当 3K 复杂噪点扫描图超过方舟上传体积阈值时回退为 Q96 高品质 JPEG
QByteArray encodeImageForArkPayload(const QImage& img, int maxBytes, QString* outMime)
{
    QByteArray pngBytes;
    {
        QBuffer buf(&pngBytes);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "PNG");
    }
    if (!pngBytes.isEmpty() && (maxBytes <= 0 || pngBytes.size() <= maxBytes)) {
        if (outMime) *outMime = QStringLiteral("image/png");
        return pngBytes;
    }

    QByteArray jpgBytes;
    {
        QBuffer buf(&jpgBytes);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "JPEG", 96);
    }
    if (!jpgBytes.isEmpty()) {
        if (outMime) *outMime = QStringLiteral("image/jpeg");
        return jpgBytes;
    }

    if (outMime) *outMime = QStringLiteral("image/png");
    return pngBytes;
}

QRect computeNormalizedMaskBox1000(const QRect& maskBoundsCanvas, const QRect& roiCanvasRect)
{
    if (roiCanvasRect.isEmpty() || maskBoundsCanvas.isEmpty()) {
        return {};
    }
    const QRect local = maskBoundsCanvas.intersected(roiCanvasRect).translated(-roiCanvasRect.topLeft());
    if (local.isEmpty()) {
        return {};
    }
    const int rw = std::max(1, roiCanvasRect.width());
    const int rh = std::max(1, roiCanvasRect.height());
    const int x1 = std::clamp(static_cast<int>(std::lround(static_cast<double>(local.left()) * 1000.0 / rw)), 0, 1000);
    const int y1 = std::clamp(static_cast<int>(std::lround(static_cast<double>(local.top()) * 1000.0 / rh)), 0, 1000);
    const int x2 = std::clamp(static_cast<int>(std::lround(static_cast<double>(local.right() + 1) * 1000.0 / rw)), x1 + 1, 1000);
    const int y2 = std::clamp(static_cast<int>(std::lround(static_cast<double>(local.bottom() + 1) * 1000.0 / rh)), y1 + 1, 1000);
    return QRect(QPoint(x1, y1), QPoint(x2, y2));
}

QString prepareSingleImageEditPrompt(const QString& rawPrompt, bool fromVl)
{
    const QString trimmed = rawPrompt.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    if (fromVl) {
        return trimmed;
    }
    return QStringLiteral(
               "对画面中需要修复的破损部位执行精准局部修复：%1。"
               "修复处自然延续原画周边宣纸纤维或绢本经纬织纹、矿物颜料颗粒与墨线笔触，画面其余完好区域与色调严格保持原样不变。")
        .arg(trimmed);
}

void appendDebugLogLine(const QString& debugDir, const QString& text)
{
    if (debugDir.isEmpty()) {
        return;
    }
    QFile f(QDir(debugDir).filePath(QStringLiteral("04_request_and_prompt.txt")));
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        f.write(text.toUtf8());
        f.write("\n");
    }
}

bool isCurrentProcessLowIntegrity()
{
#ifdef Q_OS_WIN
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    DWORD needed = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &needed);
    bool isLow = false;
    if (needed > 0) {
        std::vector<std::uint8_t> buf(needed);
        if (GetTokenInformation(token, TokenIntegrityLevel, buf.data(), needed, &needed)) {
            const auto* tml = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buf.data());
            if (tml->Label.Sid) {
                const UCHAR count = *GetSidSubAuthorityCount(tml->Label.Sid);
                if (count > 0) {
                    const DWORD rid = *GetSidSubAuthority(tml->Label.Sid, static_cast<DWORD>(count - 1));
                    isLow = (rid < SECURITY_MANDATORY_MEDIUM_RID);
                }
            }
        }
    }
    CloseHandle(token);
    return isLow;
#else
    return false;
#endif
}

QString formatSaveErrorMessage(const QString& rawErr)
{
    if (!isCurrentProcessLowIntegrity()) {
        return rawErr;
    }
    return rawErr
        + QStringLiteral("\n\n检测到当前进程运行在 Windows 低完整性级别 (Low Integrity)，"
                         "通常是因为可执行文件从上级目录继承了 Low 完整性标签。"
                         "\n请在管理员终端对构建目录执行一次：\n"
                         "icacls \"<构建目录>\" /setintegritylevel \"(OI)(CI)Medium\" /T");
}

// 在后台线程执行耗时工程/图像 I/O，超过 220ms 才平滑弹出暗色进度窗（快速操作零闪烁，1GB 大图不卡死主界面）
bool runProjectIoOnWorker(
    QWidget* parent,
    const QString& title,
    const QString& initialStage,
    const std::function<bool(const io::ProjectProgressFn&)>& workerFn,
    std::atomic<bool>* cancelFlag = nullptr)
{
    QDialog progressDlg(parent, Qt::Dialog | Qt::WindowTitleHint | Qt::CustomizeWindowHint);
    progressDlg.setWindowTitle(title);
    progressDlg.setWindowModality(Qt::WindowModal);
    progressDlg.setFixedSize(cancelFlag ? 380 : 360, cancelFlag ? 136 : 102);
    progressDlg.setStyleSheet(QStringLiteral(R"(
        QDialog {
            background-color: #2B2B2B;
            color: #DCDCDC;
            font-family: "Microsoft YaHei UI", "Segoe UI", sans-serif;
            font-size: 12px;
        }
        QLabel {
            color: #DCDCDC;
            background: transparent;
            font-size: 12px;
        }
        QProgressBar {
            background-color: #1E1E1E;
            border: 1px solid #444444;
            border-radius: 4px;
            text-align: center;
            color: #EAEAEA;
            height: 18px;
        }
        QProgressBar::chunk {
            background-color: #4A90D9;
            border-radius: 3px;
        }
        QPushButton {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 4px;
            padding: 4px 14px;
            font-size: 12px;
        }
        QPushButton:hover {
            background-color: #484848;
        }
        QPushButton:disabled {
            color: #888888;
        }
    )"));

    auto* lay = new QVBoxLayout(&progressDlg);
    lay->setContentsMargins(16, 14, 16, 14);
    lay->setSpacing(10);

    auto* stageLbl = new QLabel(initialStage, &progressDlg);
    auto* bar = new QProgressBar(&progressDlg);
    bar->setRange(0, 100);
    bar->setValue(0);
    lay->addWidget(stageLbl);
    lay->addWidget(bar);

    if (cancelFlag) {
        auto* btnRow = new QHBoxLayout();
        btnRow->addStretch(1);
        auto* cancelBtn = new QPushButton(QStringLiteral("取消"), &progressDlg);
        cancelBtn->setCursor(Qt::PointingHandCursor);
        QObject::connect(cancelBtn, &QPushButton::clicked, &progressDlg, [cancelFlag, cancelBtn, stageLbl]() {
            cancelFlag->store(true, std::memory_order_release);
            cancelBtn->setEnabled(false);
            stageLbl->setText(QStringLiteral("正在取消..."));
        });
        btnRow->addWidget(cancelBtn);
        lay->addLayout(btnRow);
    }

    QEventLoop loop;
    std::atomic<bool> finished{false};
    std::atomic<bool> resultOk{false};

    QTimer showTimer;
    showTimer.setSingleShot(true);
    QObject::connect(&showTimer, &QTimer::timeout, &progressDlg, [&]() {
        if (!finished.load(std::memory_order_acquire) && parent && parent->isVisible()) {
            progressDlg.show();
        }
    });
    showTimer.start(220);

    std::thread worker([&]() {
        const bool ok = workerFn([&](int pct, const QString& text) {
            QMetaObject::invokeMethod(
                &progressDlg,
                [bar, stageLbl, pct, text]() {
                    bar->setValue(std::clamp(pct, 0, 100));
                    if (!text.isEmpty()) {
                        stageLbl->setText(text);
                    }
                },
                Qt::QueuedConnection);
        });
        resultOk.store(ok, std::memory_order_release);
        finished.store(true, std::memory_order_release);
        QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
    });

    if (!finished.load(std::memory_order_acquire)) {
        loop.exec();
    }
    showTimer.stop();
    if (worker.joinable()) {
        worker.join();
    }
    if (progressDlg.isVisible()) {
        progressDlg.close();
    }
    return resultOk.load(std::memory_order_acquire);
}

QString buildOrderedExportFilter(io::ExportImageFormat primary)
{
    static constexpr io::ExportImageFormat kAllFormats[] = {
        io::ExportImageFormat::Tiff,
        io::ExportImageFormat::Png,
        io::ExportImageFormat::Jpeg,
        io::ExportImageFormat::Webp,
        io::ExportImageFormat::Bmp,
    };
    QStringList parts;
    parts.append(io::ImageExportService::fileDialogFilterForFormat(primary));
    for (io::ExportImageFormat fmt : kAllFormats) {
        if (fmt != primary) {
            parts.append(io::ImageExportService::fileDialogFilterForFormat(fmt));
        }
    }
    return parts.join(QStringLiteral(";;"));
}

} // namespace

PaintingRestoreWorkspace::PaintingRestoreWorkspace(QWidget* parent)
    : QWidget(parent)
{
    m_document = new doc::Document(QSize(1600, 1200), this);
    m_document->resetWithDemoGroups();

    m_colorService = new editor::ColorService(this);
    m_toolManager = new editor::ToolManager(this);
    m_aiPromptProvider = new ai::OnlineApiRestorePromptProvider(this);
    m_aiProvider = new ai::OnlineApiRestorationProvider(this);

    editor::registerDefaultEditorTools(*m_toolManager);

    setupUi();
    applyStyleSheet();
    syncAiSettingsFromStore();

    m_toolManager->setContext(editor::ToolContext{
        m_document,
        m_colorService,
        m_canvasViewport->viewportTransform()
    });
    m_originalSceneAdapter = new OriginalPaintingSceneAdapter(this);
    m_originalSceneAdapter->setDocument(m_document);
    m_originalCanvasViewport->setSceneAdapter(m_originalSceneAdapter);

    m_canvasViewport->setDocument(m_document);
    m_canvasViewport->setToolManager(m_toolManager);
    m_groupStrip->setDocument(m_document);
    m_inspector->setDocument(m_document);

    // 多画布同步：主原图、全部追加参考原图与右侧可编辑修复画布共享缩放、滚动与平移
    connect(m_canvasViewport, &editor::CanvasViewport::viewChanged, this, [this]() {
        syncAllCanvasViewsFrom(m_canvasViewport);
    });
    connect(m_originalCanvasViewport, &editor::CanvasViewport::viewChanged, this, [this]() {
        syncAllCanvasViewsFrom(m_originalCanvasViewport);
    });
    connect(m_document, &doc::Document::originalImageChanged, this, [this]() {
        syncAllCanvasViewsFrom(m_canvasViewport);
    });
    syncAllCanvasViewsFrom(m_canvasViewport);

    if (auto* cropTool = dynamic_cast<editor::CropTool*>(m_toolManager->tool(editor::ToolId::Crop))) {
        m_inspector->setCropTool(cropTool);
        connect(cropTool, &editor::CropTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
        connect(cropTool, &editor::CropTool::cropCommitted, this, [this](const QRect&) {
            m_canvasViewport->fitToViewport();
        });
        connect(cropTool, &editor::CropTool::cropCancelled, this, [this]() {
            m_toolManager->setActiveTool(editor::ToolId::None);
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::cropCommitRequested, this, [this, cropTool]() {
            cropTool->commitCrop(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::cropResetRequested, this, [this, cropTool]() {
            cropTool->resetCrop(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::cropCancelRequested, this, [this, cropTool]() {
            cropTool->resetCrop(m_toolManager->context());
            m_toolManager->setActiveTool(editor::ToolId::None);
        });
    }

    if (auto* moveTool = dynamic_cast<editor::MoveTool*>(m_toolManager->tool(editor::ToolId::Move))) {
        m_inspector->setMoveTool(moveTool);
        connect(moveTool, &editor::MoveTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
        connect(moveTool, &editor::MoveTool::freeTransformRequested, this, [this]() {
            if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
                m_toolManager->setActiveTool(editor::ToolId::Lasso);
            }
            if (auto* lt = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso))) {
                if (!lt->isTransforming()) {
                    lt->beginFreeTransform(m_toolManager->context());
                }
            }
        });
    }

    if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso))) {
        m_inspector->setLassoTool(lassoTool);
        connect(lassoTool, &editor::LassoTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoSelectionFreeTransformRequested, this, [this, lassoTool]() {
            if (lassoTool->transformMode() == editor::LassoTransformMode::SelectionFreeTransform) {
                lassoTool->cancelTransform(m_toolManager->context());
                return;
            }
            if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
                m_toolManager->setActiveTool(editor::ToolId::Lasso);
            }
            lassoTool->beginSelectionFreeTransform(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoDistortRequested, this, [this, lassoTool]() {
            if (lassoTool->transformMode() == editor::LassoTransformMode::SelectionDistort) {
                lassoTool->cancelTransform(m_toolManager->context());
                return;
            }
            if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
                m_toolManager->setActiveTool(editor::ToolId::Lasso);
            }
            lassoTool->beginSelectionDistort(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoFreeTransformRequested, this, [this, lassoTool]() {
            if (lassoTool->transformMode() == editor::LassoTransformMode::FreeTransform) {
                lassoTool->cancelTransform(m_toolManager->context());
                return;
            }
            if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
                m_toolManager->setActiveTool(editor::ToolId::Lasso);
            }
            lassoTool->beginFreeTransform(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoTransformCommitRequested, this, [this, lassoTool]() {
            lassoTool->commitTransform(m_toolManager->context());
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoTransformResetRequested, this, [lassoTool]() {
            lassoTool->resetTransform();
        });
        connect(m_inspector, &editor::PropertyInspectorPanel::lassoTransformCancelRequested, this, [this, lassoTool]() {
            lassoTool->cancelTransform(m_toolManager->context());
        });
    }

    if (auto* cloneTool = dynamic_cast<editor::CloneStampTool*>(m_toolManager->tool(editor::ToolId::CloneStamp))) {
        m_inspector->setCloneStampTool(cloneTool);
        connect(cloneTool, &editor::CloneStampTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
    }

    if (auto* healingTool = dynamic_cast<editor::SpotHealingTool*>(m_toolManager->tool(editor::ToolId::SpotHealing))) {
        m_inspector->setSpotHealingTool(healingTool);
        connect(healingTool, &editor::SpotHealingTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
    }

    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        m_inspector->setAiRestoreTool(aiTool);
        connect(aiTool, &editor::AiRestoreTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
        connect(aiTool, &editor::AiRestoreTool::executeRequested, this, &PaintingRestoreWorkspace::onExecuteAiRestore);
        connect(aiTool, &editor::AiRestoreTool::cancelRequested, this, &PaintingRestoreWorkspace::onCancelAiRestore);
        connect(aiTool, &editor::AiRestoreTool::compareOriginalChanged,
                this, &PaintingRestoreWorkspace::onAiCompareOriginalChanged);
        connect(aiTool, &editor::AiRestoreTool::maskChanged, this, [this, aiTool]() {
            // 若用户框选/涂抹了全新的位置，自动清理上一处由 VL 自动回显的旧提示词，避免串用到新区域
            if (!m_lastAutoGeneratedPrompt.isEmpty()
                && aiTool->hasMask()
                && aiTool->maskBounds() != m_lastAutoPromptBounds
                && aiTool->customPrompt().trimmed() == m_lastAutoGeneratedPrompt) {
                m_lastAutoGeneratedPrompt.clear();
                m_lastAutoPromptBounds = QRect();
                aiTool->setCustomPrompt(QString());
            }
        });
    }

    if (auto* autoColorTool = dynamic_cast<editor::AutoColorTool*>(m_toolManager->tool(editor::ToolId::AutoColor))) {
        m_inspector->setAutoColorTool(autoColorTool);
        connect(autoColorTool, &editor::AutoColorTool::overlayUpdated, m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
    }

    if (auto* mattingTool = dynamic_cast<editor::AiMattingTool*>(m_toolManager->tool(editor::ToolId::AiMatting))) {
        m_inspector->setAiMattingTool(mattingTool);
        connect(mattingTool, &editor::AiMattingTool::overlayUpdated,
                m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
        connect(mattingTool, &editor::AiMattingTool::promptsChanged,
                this, &PaintingRestoreWorkspace::onAiMattingPromptsChanged);
        connect(mattingTool, &editor::AiMattingTool::refineParamsChanged,
                this, &PaintingRestoreWorkspace::onAiMattingRefineChanged);
        connect(mattingTool, &editor::AiMattingTool::manualBrushEdited,
                this, &PaintingRestoreWorkspace::onAiMattingRefineChanged);
        connect(mattingTool, &editor::AiMattingTool::applyRequested,
                this, &PaintingRestoreWorkspace::onApplyAiMatting);
        connect(mattingTool, &editor::AiMattingTool::cancelRequested,
                this, &PaintingRestoreWorkspace::onCancelAiMatting);
    }

    if (auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore))) {
        m_inspector->setHdRestoreTool(hdTool);
        connect(hdTool, &editor::HdRestoreTool::overlayUpdated,
                m_canvasViewport, &editor::CanvasViewport::requestOverlayRedraw);
        connect(hdTool, &editor::HdRestoreTool::executeRequested,
                this, &PaintingRestoreWorkspace::onExecuteHdRestore);
        connect(hdTool, &editor::HdRestoreTool::cancelRequested,
                this, &PaintingRestoreWorkspace::onCancelHdRestore);
        connect(hdTool, &editor::HdRestoreTool::compareOriginalChanged,
                this, &PaintingRestoreWorkspace::onHdCompareOriginalChanged);
    }

    connect(m_canvasViewport, &editor::CanvasViewport::imageFilesDropped, this, [this](const QStringList& paths) {
        if (paths.isEmpty()) {
            return;
        }
        for (const QString& path : paths) {
            if (QFileInfo(path).suffix().compare(QStringLiteral("yhproj"), Qt::CaseInsensitive) == 0) {
                QString err;
                if (!openProjectFile(path, &err)) {
                    QMessageBox::warning(this, QStringLiteral("打开项目失败"), err);
                }
                return;
            }
        }
        QStringList failedErrors;
        for (const QString& path : paths) {
            QString err;
            if (!openImageOrReferenceFile(path, &err)) {
                failedErrors.append(QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), err));
            }
        }
        if (!failedErrors.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("打开图片失败"), failedErrors.join(QStringLiteral("\n")));
        }
    });

    connect(m_document, &doc::Document::modifiedChanged,
            this, &PaintingRestoreWorkspace::modifiedStateChanged);
    connect(m_document, &doc::Document::structureChanged, this, [this]() {
        m_colorGradingHistogramDirty = true;
        syncAiResultLayerAvailability();
        syncHdResultLayerAvailability();
        syncAutoColorUi();
        syncColorGradingUi();
        refreshColorGradingHistogramIfActive();
    });
    connect(m_document, &doc::Document::autoColorPreviewChanged, this, [this]() {
        m_colorGradingHistogramDirty = true;
        syncAutoColorUi();
        refreshColorGradingHistogramIfActive();
    });
    connect(m_document, &doc::Document::colorGradingChanged, this, [this]() {
        syncColorGradingUi();
    });

    connect(m_toolManager, &editor::ToolManager::activeToolChanged, this, [this](editor::ToolId id) {
        m_inspector->setActiveTool(id);
        syncToolButtons(id);
        if (id == editor::ToolId::ManualColor) {
            syncColorGradingUi();
            refreshColorGradingHistogramIfActive();
        }
    });

    connect(m_groupStrip, &editor::GroupLayerStripWidget::addLayerRequested, this, [this]() {
        m_document->addRasterLayerToActiveGroup();
    });
    connect(m_groupStrip, &editor::GroupLayerStripWidget::removeLayerOrGroupRequested, this, [this]() {
        m_document->removeActiveLayerOrGroup();
    });

    connect(m_inspector, &editor::PropertyInspectorPanel::colorRangeRequested,
            this, &PaintingRestoreWorkspace::onOpenColorRangeDialog);
    connect(this, &PaintingRestoreWorkspace::returnHomeRequested,
            this, &PaintingRestoreWorkspace::closeColorRangeDialogIfOpen);
    connect(this, &PaintingRestoreWorkspace::returnHomeRequested,
            this, &PaintingRestoreWorkspace::onCancelAiRestore);

    connect(m_inspector, &editor::PropertyInspectorPanel::aiAnalyzePromptRequested,
            this, &PaintingRestoreWorkspace::onAnalyzeAiRestorePrompt);
    connect(m_inspector, &editor::PropertyInspectorPanel::aiRestoreTriggered,
            this, &PaintingRestoreWorkspace::onExecuteAiRestore);
    connect(m_inspector, &editor::PropertyInspectorPanel::aiRestoreCancelRequested,
            this, &PaintingRestoreWorkspace::onCancelAiRestore);
    connect(m_inspector, &editor::PropertyInspectorPanel::aiCompareOriginalChanged,
            this, &PaintingRestoreWorkspace::onAiCompareOriginalChanged);
    connect(m_inspector, &editor::PropertyInspectorPanel::aiSettingsRequested,
            this, &PaintingRestoreWorkspace::onOpenPreferencesDialog);

    connect(m_inspector, &editor::PropertyInspectorPanel::aiMattingApplyRequested,
            this, &PaintingRestoreWorkspace::onApplyAiMatting);
    connect(m_inspector, &editor::PropertyInspectorPanel::aiMattingCancelRequested,
            this, &PaintingRestoreWorkspace::onCancelAiMatting);
    connect(m_inspector, &editor::PropertyInspectorPanel::aiMattingResetRequested,
            this, [this]() { resetAiMattingSession(true); });
    connect(m_inspector, &editor::PropertyInspectorPanel::aiMattingUndoPromptRequested,
            this, [this]() {
                if (auto* mattingTool = dynamic_cast<editor::AiMattingTool*>(m_toolManager->tool(editor::ToolId::AiMatting))) {
                    mattingTool->undoLastPrompt();
                }
            });

    connect(m_inspector, &editor::PropertyInspectorPanel::hdAnalyzePromptRequested,
            this, &PaintingRestoreWorkspace::onAnalyzeHdRestorePrompt);
    connect(m_inspector, &editor::PropertyInspectorPanel::hdRestoreTriggered,
            this, &PaintingRestoreWorkspace::onExecuteHdRestore);
    connect(m_inspector, &editor::PropertyInspectorPanel::hdRestoreCancelRequested,
            this, &PaintingRestoreWorkspace::onCancelHdRestore);
    connect(m_inspector, &editor::PropertyInspectorPanel::hdCompareOriginalChanged,
            this, &PaintingRestoreWorkspace::onHdCompareOriginalChanged);
    connect(m_inspector, &editor::PropertyInspectorPanel::hdStrengthChanged,
            this, &PaintingRestoreWorkspace::onHdStrengthChanged);

    connect(m_inspector, &editor::PropertyInspectorPanel::layerExtractRequested,
            this, [this](const algo::LayerExtractionParams& params) {
                executeLayerExtraction(params);
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::layerExtractAllColorsRequested,
            this, [this](const algo::LayerExtractionParams& baseParams) {
                executeBatchColorExtraction(baseParams);
            });

    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorOptionsChanged,
            this, [this](const algo::AutoColorCalibrationOptions& opts) {
                m_autoColorOptions = opts;
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorReferenceImageRequested,
            this, &PaintingRestoreWorkspace::onRunAutoColorFromReferenceImage);
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorPreviewToggled,
            this, [this](bool enabled) {
                m_autoColorPreviewEnabled = enabled;
                if (m_document) {
                    m_document->setAutoColorPreviewEnabled(enabled);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorStrengthChanged,
            this, [this](int percent) {
                m_autoColorStrength = std::clamp(percent, 0, 100);
                if (m_document) {
                    m_document->setAutoColorPreviewStrength(static_cast<float>(m_autoColorStrength) / 100.0f);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorPatchColorChanged,
            this, &PaintingRestoreWorkspace::onAutoColorPatchTweaked);
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorResetPatchRequested,
            this, &PaintingRestoreWorkspace::onAutoColorResetPatch);
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorBakeRequested,
            this, &PaintingRestoreWorkspace::onBakeAutoColorToActiveLayer);
    connect(m_inspector, &editor::PropertyInspectorPanel::autoColorClearRequested,
            this, &PaintingRestoreWorkspace::onClearAutoColor);

    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingPreviewToggled,
            this, [this](bool enabled) {
                if (m_document) {
                    m_document->setColorGradingPreviewEnabled(enabled);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingAddLayerRequested,
            this, [this](algo::ColorGradingLayerType type) {
                if (!m_document) {
                    return;
                }
                const QString newId = m_document->addColorGradingLayer(type);
                syncColorGradingUi(newId);
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingStandardStackRequested,
            this, [this]() {
                if (!m_document) {
                    return;
                }
                m_document->createStandardColorGradingStack();
                const auto& layers = m_document->colorGradingStack().layers;
                syncColorGradingUi(layers.empty() ? QString() : layers.front().id);
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingLayerUpdated,
            this, [this](const algo::ColorGradingLayer& layer) {
                if (m_document) {
                    m_document->updateColorGradingLayer(layer);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingLayerEnabledChanged,
            this, [this](const QString& layerId, bool enabled) {
                if (m_document) {
                    m_document->setColorGradingLayerEnabled(layerId, enabled);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingLayerMoveRequested,
            this, [this](const QString& layerId, int delta) {
                if (m_document && m_document->moveColorGradingLayer(layerId, delta)) {
                    syncColorGradingUi(layerId);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingLayerRemoveRequested,
            this, [this](const QString& layerId) {
                if (m_document) {
                    m_document->removeColorGradingLayer(layerId);
                }
            });
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingBakeRequested,
            this, &PaintingRestoreWorkspace::onBakeColorGradingToActiveLayer);
    connect(m_inspector, &editor::PropertyInspectorPanel::colorGradingClearRequested,
            this, [this]() {
                if (m_document) {
                    m_document->clearColorGradingStack();
                }
            });

    syncAutoColorUi();
    syncColorGradingUi();
    syncAiMattingModelStatus();

    connect(m_aiPromptProvider, &ai::IRestorePromptProvider::progressChanged,
            this, &PaintingRestoreWorkspace::onAiPromptProgress);
    connect(m_aiPromptProvider, &ai::IRestorePromptProvider::completed,
            this, &PaintingRestoreWorkspace::onAiPromptCompleted);
    connect(m_aiProvider, &ai::IAiRestorationProvider::progressChanged,
            this, &PaintingRestoreWorkspace::onAiRestoreProgress);
    connect(m_aiProvider, &ai::IAiRestorationProvider::completed,
            this, &PaintingRestoreWorkspace::onAiRestoreCompleted);
}

PaintingRestoreWorkspace::~PaintingRestoreWorkspace()
{
    onCancelAiRestore();
    onCancelAiMatting();
    onCancelHdRestore();
    closeColorRangeDialogIfOpen();
}

void PaintingRestoreWorkspace::syncAiSettingsFromStore()
{
    const core::AppSettingsData settings = core::AppSettings::instance().load();
    const QString arkKey = settings.arkApiKey.trimmed();
    m_aiPromptProvider->setConfig(ai::AiRestorePromptConfig{
        settings.aiPromptApiEndpoint,
        arkKey,
        settings.aiPromptModelName,
        settings.aiTimeoutSeconds * 1000
    });
    m_aiProvider->setConfig(ai::AiEndpointConfig{
        settings.aiApiEndpoint,
        arkKey,
        settings.aiModelName,
        settings.aiTimeoutSeconds * 1000
    });
    if (m_inspector) {
        m_inspector->setAiConfigSummary(
            settings.aiPromptModelName,
            settings.aiModelName,
            !arkKey.isEmpty());
    }
}

void PaintingRestoreWorkspace::triggerAiRestore()
{
    onExecuteAiRestore();
}

void PaintingRestoreWorkspace::applyAutoColorCalibrationResult(const algo::AutoColorCalibrationResult& result)
{
    applyAutoColorResult(result);
}

editor::ColorRangeDialog* PaintingRestoreWorkspace::activeColorRangeDialog() const noexcept
{
    return m_colorRangeDialog.data();
}

bool PaintingRestoreWorkspace::isDocumentModified() const
{
    return m_document ? m_document->isModified() : false;
}

void PaintingRestoreWorkspace::populateMenuBar(QMenuBar* menuBar)
{
    if (!menuBar) {
        return;
    }
    menuBar->clear();

    // 文件(F)
    QMenu* fileMenu = menuBar->addMenu(QStringLiteral("文件(&F)"));
    QAction* openImgAct = fileMenu->addAction(QStringLiteral("打开图片..."));
    openImgAct->setObjectName(QStringLiteral("openImageMenuAction"));
    openImgAct->setShortcut(QKeySequence::Open);
    connect(openImgAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onOpenImage);

    QAction* openProjAct = fileMenu->addAction(QStringLiteral("打开项目..."));
    openProjAct->setObjectName(QStringLiteral("openProjectMenuAction"));
    openProjAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    connect(openProjAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onOpenProject);

    QAction* placeImgAct = fileMenu->addAction(QStringLiteral("置入图片为新图层..."));
    connect(placeImgAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onPlaceImageAsLayer);

    fileMenu->addSeparator();
    QAction* saveProjAct = fileMenu->addAction(QStringLiteral("保存项目"));
    saveProjAct->setObjectName(QStringLiteral("saveProjectMenuAction"));
    saveProjAct->setShortcut(QKeySequence::Save);
    connect(saveProjAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onSaveProject);

    QAction* saveAsAct = fileMenu->addAction(QStringLiteral("另存为..."));
    saveAsAct->setObjectName(QStringLiteral("saveProjectAsMenuAction"));
    saveAsAct->setShortcut(QKeySequence::SaveAs);
    connect(saveAsAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onSaveProjectAs);

    QAction* exportImgAct = fileMenu->addAction(QStringLiteral("导出图像..."));
    exportImgAct->setObjectName(QStringLiteral("exportImageMenuAction"));
    exportImgAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_S));
    connect(exportImgAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onExportImage);

    fileMenu->addSeparator();
    QAction* returnAct = fileMenu->addAction(QStringLiteral("返回主界面"));
    connect(returnAct, &QAction::triggered, this, &PaintingRestoreWorkspace::returnHomeRequested);

    // 编辑(E)
    QMenu* editMenu = menuBar->addMenu(QStringLiteral("编辑(&E)"));
    QAction* undoAct = editMenu->addAction(QStringLiteral("撤销"));
    undoAct->setShortcut(QKeySequence::Undo);
    undoAct->setEnabled(m_document->history()->canUndo());
    connect(undoAct, &QAction::triggered, m_document->history(), &doc::HistoryManager::undo);
    connect(m_document->history(), &doc::HistoryManager::canUndoChanged, undoAct, &QAction::setEnabled);

    QAction* redoAct = editMenu->addAction(QStringLiteral("重做"));
    redoAct->setShortcut(QKeySequence::Redo);
    redoAct->setEnabled(m_document->history()->canRedo());
    connect(redoAct, &QAction::triggered, m_document->history(), &doc::HistoryManager::redo);
    connect(m_document->history(), &doc::HistoryManager::canRedoChanged, redoAct, &QAction::setEnabled);

    editMenu->addSeparator();
    QAction* canvasSizeAct = editMenu->addAction(QStringLiteral("画布大小..."));
    canvasSizeAct->setObjectName(QStringLiteral("canvasSizeMenuAction"));
    canvasSizeAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C));
    connect(canvasSizeAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onOpenCanvasSizeDialog);

    QAction* moveToolAct = editMenu->addAction(QStringLiteral("移动工具"));
    moveToolAct->setObjectName(QStringLiteral("moveToolMenuAction"));
    moveToolAct->setShortcut(QKeySequence(Qt::Key_V));
    connect(moveToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::Move);
    });

    QAction* cropToolAct = editMenu->addAction(QStringLiteral("裁剪工具"));
    cropToolAct->setShortcut(QKeySequence(Qt::Key_C));
    connect(cropToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::Crop);
    });

    QAction* cloneToolAct = editMenu->addAction(QStringLiteral("仿制图章"));
    cloneToolAct->setObjectName(QStringLiteral("cloneStampMenuAction"));
    cloneToolAct->setShortcut(QKeySequence(Qt::Key_S));
    connect(cloneToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::CloneStamp);
    });

    QAction* healingToolAct = editMenu->addAction(QStringLiteral("污点修复画笔"));
    healingToolAct->setObjectName(QStringLiteral("spotHealingMenuAction"));
    healingToolAct->setShortcut(QKeySequence(Qt::Key_J));
    connect(healingToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::SpotHealing);
    });

    QAction* aiToolAct = editMenu->addAction(QStringLiteral("自动修复"));
    aiToolAct->setObjectName(QStringLiteral("aiAutoRestoreMenuAction"));
    aiToolAct->setShortcut(QKeySequence(Qt::Key_K));
    connect(aiToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::AiAutoRestore);
    });

    QAction* mattingToolAct = editMenu->addAction(QStringLiteral("智能抠图"));
    mattingToolAct->setObjectName(QStringLiteral("aiMattingMenuAction"));
    connect(mattingToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::AiMatting);
    });

    QAction* hdToolAct = editMenu->addAction(QStringLiteral("高清修复"));
    hdToolAct->setObjectName(QStringLiteral("hdRestoreMenuAction"));
    connect(hdToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::HdRestore);
    });

    QAction* layerExtractAct = editMenu->addAction(QStringLiteral("分层提取"));
    layerExtractAct->setObjectName(QStringLiteral("layerExtractMenuAction"));
    connect(layerExtractAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::LayerExtract);
    });

    QAction* autoColorAct = editMenu->addAction(QStringLiteral("自动校色 (24色卡)"));
    autoColorAct->setObjectName(QStringLiteral("autoColorMenuAction"));
    connect(autoColorAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::AutoColor);
    });

    QAction* colorGradingAct = editMenu->addAction(QStringLiteral("调色"));
    colorGradingAct->setObjectName(QStringLiteral("colorGradingMenuAction"));
    connect(colorGradingAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::ManualColor);
    });

    QAction* freeTransformAct = editMenu->addAction(QStringLiteral("自由变换"));
    freeTransformAct->setObjectName(QStringLiteral("freeTransformMenuAction"));
    freeTransformAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_T));
    connect(freeTransformAct, &QAction::triggered, this, [this]() {
        if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
            m_toolManager->setActiveTool(editor::ToolId::Lasso);
        }
        if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso))) {
            if (!lassoTool->isTransforming()) {
                lassoTool->beginFreeTransform(m_toolManager->context());
            }
        }
    });

    editMenu->addSeparator();
    QAction* zoomInAct = editMenu->addAction(QStringLiteral("放大画布"));
    zoomInAct->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Equal), QKeySequence(Qt::CTRL | Qt::Key_Plus)});
    connect(zoomInAct, &QAction::triggered, this, [this]() { m_canvasViewport->zoomByFactor(1.25); });

    QAction* zoomOutAct = editMenu->addAction(QStringLiteral("缩小画布"));
    zoomOutAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Minus));
    connect(zoomOutAct, &QAction::triggered, this, [this]() { m_canvasViewport->zoomByFactor(0.8); });

    QAction* fitViewAct = editMenu->addAction(QStringLiteral("适配窗口"));
    fitViewAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    connect(fitViewAct, &QAction::triggered, m_canvasViewport, &editor::CanvasViewport::fitToViewport);

    QAction* actualPxAct = editMenu->addAction(QStringLiteral("100% 实际像素"));
    actualPxAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_1));
    connect(actualPxAct, &QAction::triggered, m_canvasViewport, &editor::CanvasViewport::resetToActualPixels);

    // 图层(L)
    QMenu* layerMenu = menuBar->addMenu(QStringLiteral("图层(&L)"));
    QAction* newLayerAct = layerMenu->addAction(QStringLiteral("新建图层"));
    newLayerAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    connect(newLayerAct, &QAction::triggered, this, [this]() { m_document->addRasterLayerToActiveGroup(); });

    QAction* dupLayerAct = layerMenu->addAction(QStringLiteral("通过拷贝的图层 / 复制图层"));
    dupLayerAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_J));
    connect(dupLayerAct, &QAction::triggered, this, [this]() {
        if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
            lassoTool && lassoTool->isTransforming()) {
            return;
        }
        m_document->duplicateActiveLayer();
    });

    QAction* cutLayerAct = layerMenu->addAction(QStringLiteral("通过剪切的图层"));
    cutLayerAct->setObjectName(QStringLiteral("layerViaCutMenuAction"));
    cutLayerAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_J));
    connect(cutLayerAct, &QAction::triggered, this, [this]() {
        if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
            lassoTool && lassoTool->isTransforming()) {
            return;
        }
        m_document->layerViaCut();
    });

    QAction* newGroupAct = layerMenu->addAction(QStringLiteral("新建组"));
    newGroupAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));
    connect(newGroupAct, &QAction::triggered, this, [this]() { m_document->addGroup(); });

    layerMenu->addSeparator();
    QAction* moveUpAct = layerMenu->addAction(QStringLiteral("上移一层"));
    moveUpAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_BracketRight));
    connect(moveUpAct, &QAction::triggered, this, [this]() {
        if (m_document->activeLayer()) {
            m_document->moveActiveLayerOrder(+1);
        } else {
            m_document->moveActiveGroupOrder(+1);
        }
    });

    QAction* moveDownAct = layerMenu->addAction(QStringLiteral("下移一层"));
    moveDownAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_BracketLeft));
    connect(moveDownAct, &QAction::triggered, this, [this]() {
        if (m_document->activeLayer()) {
            m_document->moveActiveLayerOrder(-1);
        } else {
            m_document->moveActiveGroupOrder(-1);
        }
    });

    QAction* mergeDownAct = layerMenu->addAction(QStringLiteral("向下合并图层"));
    mergeDownAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    connect(mergeDownAct, &QAction::triggered, this, [this]() { m_document->mergeActiveLayerDown(); });

    QAction* mergeGroupAct = layerMenu->addAction(QStringLiteral("合并当前组"));
    connect(mergeGroupAct, &QAction::triggered, this, [this]() { m_document->mergeActiveGroup(); });

    layerMenu->addSeparator();
    QAction* toggleVisAct = layerMenu->addAction(QStringLiteral("显示/隐藏当前图层或组"));
    connect(toggleVisAct, &QAction::triggered, this, [this]() {
        if (auto node = m_document->activeTargetNode()) {
            m_document->setNodeVisible(node->id(), !node->isVisible());
        }
    });

    QAction* toggleLockAct = layerMenu->addAction(QStringLiteral("锁定/解锁当前图层或组"));
    connect(toggleLockAct, &QAction::triggered, this, [this]() {
        if (auto node = m_document->activeTargetNode()) {
            m_document->setNodeLocked(node->id(), !node->isLocked());
        }
    });

    layerMenu->addSeparator();
    QAction* delLayerAct = layerMenu->addAction(QStringLiteral("删除当前图层/组"));
    connect(delLayerAct, &QAction::triggered, this, [this]() { m_document->removeActiveLayerOrGroup(); });

    // 选择(S)
    QMenu* selectMenu = menuBar->addMenu(QStringLiteral("选择(&S)"));
    QAction* selectAllAct = selectMenu->addAction(QStringLiteral("全选"));
    selectAllAct->setObjectName(QStringLiteral("selectAllMenuAction"));
    selectAllAct->setShortcut(QKeySequence::SelectAll);
    connect(selectAllAct, &QAction::triggered, this, [this]() {
        m_document->selectAll();
    });

    QAction* deselectAct = selectMenu->addAction(QStringLiteral("取消选择"));
    deselectAct->setObjectName(QStringLiteral("deselectMenuAction"));
    deselectAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    connect(deselectAct, &QAction::triggered, this, [this]() {
        m_document->deselect();
    });

    QAction* invertSelAct = selectMenu->addAction(QStringLiteral("反选"));
    invertSelAct->setObjectName(QStringLiteral("invertSelectionMenuAction"));
    invertSelAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I));
    connect(invertSelAct, &QAction::triggered, this, [this]() {
        m_document->invertSelection();
    });

    selectMenu->addSeparator();
    QAction* colorRangeAct = selectMenu->addAction(QStringLiteral("色彩范围..."));
    colorRangeAct->setObjectName(QStringLiteral("colorRangeMenuAction"));
    connect(colorRangeAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onOpenColorRangeDialog);

    QAction* featherSelAct = selectMenu->addAction(QStringLiteral("羽化选区..."));
    featherSelAct->setObjectName(QStringLiteral("featherSelectionMenuAction"));
    featherSelAct->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F6));
    connect(featherSelAct, &QAction::triggered, this, [this]() {
        if (m_document->selection()->isEmpty()) {
            QMessageBox::information(this, QStringLiteral("羽化选区"), QStringLiteral("当前没有活动选区。"));
            return;
        }
        bool ok = false;
        const int radius = QInputDialog::getInt(
            this,
            QStringLiteral("羽化选区"),
            QStringLiteral("羽化半径 (像素):"),
            4, 1, 100, 1, &ok);
        if (ok) {
            m_document->featherSelection(radius);
        }
    });

    QAction* freeTfSelAct = selectMenu->addAction(QStringLiteral("变换选区 (自由变换)"));
    freeTfSelAct->setObjectName(QStringLiteral("freeTransformSelectionMenuAction"));
    connect(freeTfSelAct, &QAction::triggered, this, [this]() {
        if (m_document->selection()->isEmpty()) {
            return;
        }
        if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
            m_toolManager->setActiveTool(editor::ToolId::Lasso);
        }
        if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso))) {
            if (!lassoTool->isTransforming()) {
                lassoTool->beginSelectionFreeTransform(m_toolManager->context());
            }
        }
    });

    QAction* distortSelAct = selectMenu->addAction(QStringLiteral("变换选区 (扭曲)"));
    distortSelAct->setObjectName(QStringLiteral("distortSelectionMenuAction"));
    connect(distortSelAct, &QAction::triggered, this, [this]() {
        if (m_document->selection()->isEmpty()) {
            return;
        }
        if (m_toolManager->activeToolId() != editor::ToolId::Lasso) {
            m_toolManager->setActiveTool(editor::ToolId::Lasso);
        }
        if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso))) {
            if (!lassoTool->isTransforming()) {
                lassoTool->beginSelectionDistort(m_toolManager->context());
            }
        }
    });

    QAction* clearSelPixelsAct = selectMenu->addAction(QStringLiteral("清除选区像素"));
    clearSelPixelsAct->setObjectName(QStringLiteral("clearSelectionPixelsMenuAction"));
    clearSelPixelsAct->setShortcut(QKeySequence::Delete);
    connect(clearSelPixelsAct, &QAction::triggered, this, [this]() {
        m_document->clearSelectedPixelsOnActiveLayer();
    });

    selectMenu->addSeparator();
    QAction* lassoToolAct = selectMenu->addAction(QStringLiteral("套索工具"));
    lassoToolAct->setShortcut(QKeySequence(Qt::Key_L));
    connect(lassoToolAct, &QAction::triggered, this, [this]() {
        m_toolManager->setActiveTool(editor::ToolId::Lasso);
    });

    // 设置(T)
    QMenu* settingsMenu = menuBar->addMenu(QStringLiteral("设置(&T)"));
    QAction* prefAct = settingsMenu->addAction(QStringLiteral("AI 配置"));
    prefAct->setObjectName(QStringLiteral("preferencesMenuAction"));
    connect(prefAct, &QAction::triggered, this, &PaintingRestoreWorkspace::onOpenPreferencesDialog);
}

void PaintingRestoreWorkspace::setupUi()
{
    setObjectName(QStringLiteral("paintingRestoreWorkspace"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // 上半工作区：左属性面板 + 中央 GPU 画布视口 + 右侧工具与色彩面板
    auto* topArea = new QWidget(this);
    topArea->setObjectName(QStringLiteral("paintingTopArea"));
    auto* topLayout = new QHBoxLayout(topArea);
    topLayout->setContentsMargins(4, 4, 4, 4);
    topLayout->setSpacing(4);

    m_inspector = new editor::PropertyInspectorPanel(topArea);
    m_inspector->setFixedWidth(270);

    // 中央多画布容器：左侧主原图 + 可动态追加的只读参考原图画布 + 右侧完整可编辑修复画布（支持拖动手柄自由缩放与同步浏览）
    m_canvasSplitter = new QSplitter(Qt::Horizontal, topArea);
    m_canvasSplitter->setObjectName(QStringLiteral("paintingCanvasSplitter"));
    m_canvasSplitter->setChildrenCollapsible(false);
    m_canvasSplitter->setHandleWidth(4);

    m_originalCanvasViewport = new editor::CanvasViewport(m_canvasSplitter);
    m_originalCanvasViewport->setObjectName(QStringLiteral("originalCanvasViewport"));
    m_originalCanvasViewport->setReadOnly(true);
    m_originalCanvasViewport->setClosable(false);
    m_originalCanvasViewport->setCornerBadgeText(QStringLiteral("原图"));
    m_originalCanvasViewport->setMinimumWidth(80);

    m_canvasViewport = new editor::CanvasViewport(m_canvasSplitter);
    m_canvasViewport->setCornerBadgeText(QStringLiteral("修复画布"));
    m_canvasViewport->setMinimumWidth(120);

    m_canvasSplitter->addWidget(m_originalCanvasViewport);
    m_canvasSplitter->addWidget(m_canvasViewport);
    redistributeCanvasSplitterSizes();

    QWidget* rightPanel = createRightToolPanel();

    topLayout->addWidget(m_inspector);
    topLayout->addWidget(m_canvasSplitter, 1);
    topLayout->addWidget(rightPanel);

    // 下半区域：横向组 + 图层缩略图条
    m_groupStrip = new editor::GroupLayerStripWidget(this);

    rootLayout->addWidget(topArea, 1);
    rootLayout->addWidget(m_groupStrip);
}

QWidget* PaintingRestoreWorkspace::createRightToolPanel()
{
    auto* outerPanel = new QWidget(this);
    outerPanel->setObjectName(QStringLiteral("rightToolPanel"));
    outerPanel->setAttribute(Qt::WA_StyledBackground, true);
    outerPanel->setFixedWidth(196);

    auto* outerLayout = new QVBoxLayout(outerPanel);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->setSpacing(0);

    auto* scrollArea = new QScrollArea(outerPanel);
    scrollArea->setObjectName(QStringLiteral("rightToolScroll"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    auto* content = new QWidget(scrollArea);
    content->setObjectName(QStringLiteral("rightToolContent"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 7, 8, 7);
    layout->setSpacing(4);

    auto makeActionBtn = [content](const QString& text, const QString& objName, int height) {
        auto* btn = new QPushButton(text, content);
        btn->setObjectName(objName);
        btn->setProperty("role", QStringLiteral("panelActionBtn"));
        btn->setFixedHeight(height);
        btn->setCursor(Qt::PointingHandCursor);
        return btn;
    };

    // 顶部返回与项目/文件操作区
    auto* returnButton = makeActionBtn(QStringLiteral("返回"), QStringLiteral("returnHomeButton"), 36);
    returnButton->setProperty("role", QStringLiteral("returnHomeBtn"));
    connect(returnButton, &QPushButton::clicked, this, &PaintingRestoreWorkspace::returnHomeRequested);
    layout->addWidget(returnButton);

    auto* saveRow = new QHBoxLayout();
    saveRow->setContentsMargins(0, 0, 0, 0);
    saveRow->setSpacing(5);
    auto* saveProjBtn = makeActionBtn(QStringLiteral("保存项目"), QStringLiteral("saveProjectButton"), 26);
    auto* saveAsBtn = makeActionBtn(QStringLiteral("另存为"), QStringLiteral("saveAsButton"), 26);
    connect(saveProjBtn, &QPushButton::clicked, this, &PaintingRestoreWorkspace::onSaveProject);
    connect(saveAsBtn, &QPushButton::clicked, this, &PaintingRestoreWorkspace::onSaveProjectAs);
    saveRow->addWidget(saveProjBtn, 1);
    saveRow->addWidget(saveAsBtn, 1);
    layout->addLayout(saveRow);

    auto* openImgBtn = makeActionBtn(QStringLiteral("打开图片"), QStringLiteral("openImageButton"), 27);
    connect(openImgBtn, &QPushButton::clicked, this, &PaintingRestoreWorkspace::onOpenImage);
    layout->addWidget(openImgBtn);

    // HSV 色轮 + 三角形拾色器
    m_colorWheel = new editor::HsvColorWheelWidget(m_colorService, content);
    layout->addWidget(m_colorWheel);

    // 图层快捷操作
    auto* newLayerBtn = makeActionBtn(QStringLiteral("新建图层"), QStringLiteral("newLayerButton"), 26);
    auto* dupLayerBtn = makeActionBtn(QStringLiteral("复制图层"), QStringLiteral("duplicateLayerButton"), 26);
    auto* newGroupBtn = makeActionBtn(QStringLiteral("新建组"), QStringLiteral("newGroupButton"), 26);
    connect(newLayerBtn, &QPushButton::clicked, this, [this]() { m_document->addRasterLayerToActiveGroup(); });
    connect(dupLayerBtn, &QPushButton::clicked, this, [this]() { m_document->duplicateActiveLayer(); });
    connect(newGroupBtn, &QPushButton::clicked, this, [this]() { m_document->addGroup(); });

    layout->addWidget(newLayerBtn);
    layout->addWidget(dupLayerBtn);
    layout->addWidget(newGroupBtn);

    // 9 枚交互工具与修复/校色入口按钮（含「裁剪工具」）
    struct ToolButtonSpec {
        editor::ToolId id;
        const char* label;
        const char* objectName;
    };

    const ToolButtonSpec specs[] = {
        {editor::ToolId::Move, "移动工具", "moveToolButton"},
        {editor::ToolId::Lasso, "套索工具", "lassoToolButton"},
        {editor::ToolId::Crop, "裁剪工具", "cropToolButton"},
        {editor::ToolId::CloneStamp, "仿制图章", "cloneStampToolButton"},
        {editor::ToolId::SpotHealing, "污点修复画笔", "spotHealingToolButton"},
        {editor::ToolId::AiAutoRestore, "自动修复", "aiRestoreToolButton"},
        {editor::ToolId::AiMatting, "智能抠图", "aiMattingToolButton"},
        {editor::ToolId::HdRestore, "高清修复", "hdRestoreToolButton"},
        {editor::ToolId::LayerExtract, "分层提取", "layerExtractToolButton"},
        {editor::ToolId::AutoColor, "自动校色", "autoColorToolButton"},
        {editor::ToolId::ManualColor, "调色", "manualColorToolButton"},
        {editor::ToolId::Eyedropper, "吸管工具", "eyedropperToolButton"},
    };

    for (const auto& spec : specs) {
        auto* btn = new QPushButton(QString::fromUtf8(spec.label), content);
        btn->setObjectName(QString::fromLatin1(spec.objectName));
        btn->setProperty("role", QStringLiteral("panelToolBtn"));
        btn->setFixedHeight(26);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);

        const editor::ToolId toolId = spec.id;
        connect(btn, &QPushButton::clicked, this, [this, toolId](bool checked) {
            m_toolManager->setActiveTool(checked ? toolId : editor::ToolId::None);
        });

        m_toolButtons[toolId] = btn;
        layout->addWidget(btn);
    }

    layout->addStretch(1);

    scrollArea->setWidget(content);
    outerLayout->addWidget(scrollArea);
    return outerPanel;
}

void PaintingRestoreWorkspace::applyStyleSheet()
{
    setStyleSheet(QStringLiteral(R"(
        QWidget#paintingRestoreWorkspace, QWidget#paintingTopArea {
            background-color: #191919;
        }
        QSplitter#paintingCanvasSplitter::handle {
            background-color: #363636;
        }
        QSplitter#paintingCanvasSplitter::handle:hover {
            background-color: #5294E2;
        }
        QWidget#rightToolPanel {
            background-color: #303030;
            border: 1px solid #414141;
        }
        QScrollArea#rightToolScroll, QWidget#rightToolContent {
            background-color: #303030;
        }
        QPushButton[role="returnHomeBtn"] {
            background-color: #404040;
            color: #E2E2E2;
            border: 1px solid #545454;
            border-radius: 3px;
            font-size: 13px;
            font-weight: 500;
        }
        QPushButton[role="returnHomeBtn"]:hover {
            background-color: #4D4D4D;
            border-color: #6B6B6B;
        }
        QPushButton[role="returnHomeBtn"]:pressed {
            background-color: #323232;
        }
        QPushButton[role="panelActionBtn"], QPushButton[role="panelToolBtn"] {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 3px;
            font-size: 12px;
            padding: 2px 6px;
        }
        QPushButton[role="panelActionBtn"]:hover, QPushButton[role="panelToolBtn"]:hover {
            background-color: #474747;
            border-color: #6B6B6B;
        }
        QPushButton[role="panelActionBtn"]:pressed, QPushButton[role="panelToolBtn"]:pressed {
            background-color: #2E2E2E;
        }
        QPushButton[role="panelToolBtn"]:checked {
            background-color: #344B63;
            color: #FFFFFF;
            border: 1px solid #5294E2;
        }
        QScrollArea#rightToolScroll QScrollBar:vertical {
            background: #282828;
            width: 6px;
        }
        QScrollArea#rightToolScroll QScrollBar::handle:vertical {
            background: #4C4C4C;
            border-radius: 3px;
        }
        QScrollArea#rightToolScroll QScrollBar::add-line:vertical,
        QScrollArea#rightToolScroll QScrollBar::sub-line:vertical {
            height: 0px;
        }
    )"));
}

void PaintingRestoreWorkspace::syncToolButtons(editor::ToolId activeId)
{
    for (const auto& [id, btn] : m_toolButtons) {
        btn->setChecked(id == activeId);
    }
}

void PaintingRestoreWorkspace::syncCanvasView(
    editor::CanvasViewport* source,
    editor::CanvasViewport* target)
{
    if (!source || !target || source == target) {
        return;
    }
    const editor::ViewportTransform* srcVt = source->viewportTransform();
    const editor::ViewportTransform* dstVt = target->viewportTransform();
    if (!srcVt || !dstVt) {
        return;
    }

    const QSize srcCanvas = srcVt->canvasSize();
    const QSize dstCanvas = dstVt->canvasSize();
    double targetZoom = srcVt->zoom();
    QPointF targetPan = srcVt->panOffset();

    // 当各画布尺寸因参考图分辨率不同或高清超分/裁切/画布大小调整而不同时，按面积尺度比例保持同步缩放与相对中心对齐
    if (srcCanvas.isValid() && !srcCanvas.isEmpty()
        && dstCanvas.isValid() && !dstCanvas.isEmpty()
        && srcCanvas != dstCanvas) {
        const double srcArea = static_cast<double>(srcCanvas.width()) * static_cast<double>(srcCanvas.height());
        const double dstArea = static_cast<double>(dstCanvas.width()) * static_cast<double>(dstCanvas.height());
        const double areaScale = std::sqrt(srcArea / std::max(1.0, dstArea));
        targetZoom = std::clamp(
            srcVt->zoom() * areaScale,
            editor::ViewportTransform::kMinZoom,
            editor::ViewportTransform::kMaxZoom);

        const double srcSpanX = static_cast<double>(srcCanvas.width()) * srcVt->zoom();
        const double srcSpanY = static_cast<double>(srcCanvas.height()) * srcVt->zoom();
        const double dstSpanX = static_cast<double>(dstCanvas.width()) * targetZoom;
        const double dstSpanY = static_cast<double>(dstCanvas.height()) * targetZoom;
        if (srcSpanX > 1e-6 && srcSpanY > 1e-6) {
            targetPan = QPointF(
                srcVt->panOffset().x() * (dstSpanX / srcSpanX),
                srcVt->panOffset().y() * (dstSpanY / srcSpanY));
        }
    }

    target->applySyncedViewTransform(targetZoom, targetPan);
}

void PaintingRestoreWorkspace::syncAllCanvasViewsFrom(editor::CanvasViewport* source)
{
    if (m_syncingCanvasViews || !source) {
        return;
    }
    m_syncingCanvasViews = true;
    if (m_canvasViewport && m_canvasViewport != source) {
        syncCanvasView(source, m_canvasViewport);
    }
    if (m_originalCanvasViewport && m_originalCanvasViewport != source) {
        syncCanvasView(source, m_originalCanvasViewport);
    }
    for (const auto& entry : m_referenceCanvases) {
        if (entry.viewport && entry.viewport != source) {
            syncCanvasView(source, entry.viewport);
        }
    }
    m_syncingCanvasViews = false;
}

void PaintingRestoreWorkspace::redistributeCanvasSplitterSizes()
{
    if (!m_canvasSplitter) {
        return;
    }
    const int count = m_canvasSplitter->count();
    if (count <= 0) {
        return;
    }
    for (int i = 0; i < count; ++i) {
        m_canvasSplitter->setStretchFactor(i, 1);
    }
    const int totalW = std::max(count * 200, m_canvasSplitter->width());
    const int baseW = totalW / count;
    QList<int> sizes;
    sizes.reserve(count);
    int remaining = totalW;
    for (int i = 0; i < count; ++i) {
        const int w = (i + 1 == count) ? std::max(1, remaining) : std::max(1, baseW);
        sizes.append(w);
        remaining -= w;
    }
    m_canvasSplitter->setSizes(sizes);
}

bool PaintingRestoreWorkspace::hasActiveEditingProject() const
{
    return m_document
        && (m_document->hasOriginalImage()
            || m_document->hasVisibleContent()
            || !m_document->filePath().isEmpty());
}

editor::CanvasViewport* PaintingRestoreWorkspace::referenceCanvasViewportAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_referenceCanvases.size())) {
        return nullptr;
    }
    return m_referenceCanvases[static_cast<std::size_t>(index)].viewport;
}

ReferenceImageSceneAdapter* PaintingRestoreWorkspace::referenceSceneAdapterAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_referenceCanvases.size())) {
        return nullptr;
    }
    return m_referenceCanvases[static_cast<std::size_t>(index)].adapter;
}

bool PaintingRestoreWorkspace::openImageOrReferenceFile(const QString& filePath, QString* errorOut)
{
    if (hasActiveEditingProject()) {
        return openReferenceImageFile(filePath, errorOut);
    }
    return openImageFile(filePath, errorOut);
}

bool PaintingRestoreWorkspace::openReferenceImageFile(const QString& filePath, QString* errorOut)
{
    if (filePath.trimmed().isEmpty() || !m_canvasSplitter) {
        if (errorOut) {
            *errorOut = QStringLiteral("无效的参考图像路径。");
        }
        return false;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const io::ImageDeviceLoadResult res = io::ImageCodecService::loadImageToDevice(filePath);
    if (!res.ok) {
        QApplication::restoreOverrideCursor();
        if (errorOut) {
            *errorOut = res.errorMessage;
        }
        return false;
    }

    auto pyramid = std::make_shared<core::TiledPyramid>(res.device);
    pyramid->rebuildAll(res.imageSize);

    const QString baseName = QFileInfo(filePath).completeBaseName().trimmed();
    m_lastDialogDir = QFileInfo(filePath).absolutePath();

    auto* adapter = new ReferenceImageSceneAdapter(this);
    adapter->setImage(pyramid, res.imageSize, baseName, filePath);

    auto* vp = new editor::CanvasViewport();
    vp->setObjectName(QStringLiteral("referenceCanvasViewport_%1").arg(++m_referenceCanvasSeq));
    vp->setReadOnly(true);
    vp->setClosable(true);
    vp->setMinimumWidth(80);
    vp->setCornerBadgeText(baseName.isEmpty()
        ? QStringLiteral("原图")
        : QStringLiteral("原图 · %1").arg(baseName));
    vp->setSceneAdapter(adapter);

    connect(vp, &editor::CanvasViewport::viewChanged, this, [this, vp]() {
        syncAllCanvasViewsFrom(vp);
    });
    connect(vp, &editor::CanvasViewport::closeRequested, this, [this, vp]() {
        for (std::size_t i = 0; i < m_referenceCanvases.size(); ++i) {
            if (m_referenceCanvases[i].viewport == vp) {
                removeReferenceCanvasAt(static_cast<int>(i));
                return;
            }
        }
    });

    const int editableIdx = m_canvasSplitter->indexOf(m_canvasViewport);
    const int insertIdx = (editableIdx >= 0) ? editableIdx : m_canvasSplitter->count();
    m_canvasSplitter->insertWidget(insertIdx, vp);
    if (m_canvasSplitter->isVisible()) {
        vp->show();
    }
    m_referenceCanvases.push_back(ReferenceCanvasEntry{adapter, vp});

    redistributeCanvasSplitterSizes();
    syncAllCanvasViewsFrom(m_canvasViewport);
    QApplication::restoreOverrideCursor();
    return true;
}

void PaintingRestoreWorkspace::removeReferenceCanvasAt(int index)
{
    if (index < 0 || index >= static_cast<int>(m_referenceCanvases.size())) {
        return;
    }
    const ReferenceCanvasEntry entry = m_referenceCanvases[static_cast<std::size_t>(index)];
    m_referenceCanvases.erase(m_referenceCanvases.begin() + index);

    if (entry.viewport) {
        disconnect(entry.viewport, nullptr, this, nullptr);
        entry.viewport->setSceneAdapter(nullptr);
        entry.viewport->hide();
        entry.viewport->setParent(nullptr);
        entry.viewport->deleteLater();
    }
    if (entry.adapter) {
        disconnect(entry.adapter, nullptr, this, nullptr);
        entry.adapter->deleteLater();
    }

    redistributeCanvasSplitterSizes();
    syncAllCanvasViewsFrom(m_canvasViewport);
}

void PaintingRestoreWorkspace::clearReferenceCanvases()
{
    if (m_referenceCanvases.empty()) {
        return;
    }
    const std::vector<ReferenceCanvasEntry> entries = std::move(m_referenceCanvases);
    m_referenceCanvases.clear();

    for (const auto& entry : entries) {
        if (entry.viewport) {
            disconnect(entry.viewport, nullptr, this, nullptr);
            entry.viewport->setSceneAdapter(nullptr);
            entry.viewport->hide();
            entry.viewport->setParent(nullptr);
            entry.viewport->deleteLater();
        }
        if (entry.adapter) {
            disconnect(entry.adapter, nullptr, this, nullptr);
            entry.adapter->deleteLater();
        }
    }

    redistributeCanvasSplitterSizes();
    syncAllCanvasViewsFrom(m_canvasViewport);
}

QString PaintingRestoreWorkspace::defaultDialogDirectory() const
{
    if (!m_lastDialogDir.isEmpty() && QDir(m_lastDialogDir).exists()) {
        return m_lastDialogDir;
    }
    if (m_document && !m_document->filePath().isEmpty()) {
        const QString docDir = QFileInfo(m_document->filePath()).absolutePath();
        if (QDir(docDir).exists()) {
            return docDir;
        }
    }
    const QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (!docs.isEmpty() && QDir(docs).exists()) {
        return docs;
    }
    const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (!desktop.isEmpty() && QDir(desktop).exists()) {
        return desktop;
    }
    return QDir::homePath();
}

QString PaintingRestoreWorkspace::defaultDocumentBaseName() const
{
    if (m_document && !m_document->filePath().isEmpty()) {
        const QString base = QFileInfo(m_document->filePath()).completeBaseName().trimmed();
        if (!base.isEmpty()) {
            return base;
        }
    }
    if (m_document && m_document->activeLayer()) {
        const QString layerName = m_document->activeLayer()->name().trimmed();
        if (!layerName.isEmpty() && layerName != QStringLiteral("底图")) {
            return layerName;
        }
    }
    return QStringLiteral("未命名");
}

bool PaintingRestoreWorkspace::openImageFile(const QString& filePath, QString* errorOut)
{
    if (filePath.isEmpty()) {
        return false;
    }

    closeColorRangeDialogIfOpen();
    m_colorGradingHistogramDirty = true;
    if (auto* cloneTool = dynamic_cast<editor::CloneStampTool*>(m_toolManager->tool(editor::ToolId::CloneStamp))) {
        cloneTool->clearSource();
    }
    if (auto* healingTool = dynamic_cast<editor::SpotHealingTool*>(m_toolManager->tool(editor::ToolId::SpotHealing))) {
        healingTool->resetStrokeState();
    }
    onCancelAiRestore();
    onCancelAiMatting();
    onCancelHdRestore();
    onHdCompareOriginalChanged(false);
    m_lastHdResultLayerId = QUuid();
    m_lastAutoHdPrompt.clear();
    if (auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore))) {
        hdTool->setResultLayerId(QUuid());
        hdTool->setCustomPrompt(QString());
    }
    resetAiMattingSession(true);
    onAiCompareOriginalChanged(false);
    resetAutoColorState(true);
    m_lastAutoGeneratedPrompt.clear();
    m_lastAutoPromptBounds = QRect();
    m_lastAiResultLayerId = QUuid();
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->setResultLayerId(QUuid());
        aiTool->clearMask();
        aiTool->clearLastMask();
    }
    if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
        lassoTool && lassoTool->isTransforming()) {
        lassoTool->cancelTransform(m_toolManager->context());
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const io::ImageDeviceLoadResult res = io::ImageCodecService::loadImageToDevice(filePath);
    if (!res.ok) {
        QApplication::restoreOverrideCursor();
        if (errorOut) {
            *errorOut = res.errorMessage;
        }
        return false;
    }

    clearReferenceCanvases();
    const QString layerName = QFileInfo(filePath).completeBaseName();
    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    m_document->setDpi(res.dpi);
    m_document->loadFromPaintDevice(
        res.imageSize,
        layerName,
        QString(),
        res.device);
    m_canvasViewport->fitToViewport();
    QApplication::restoreOverrideCursor();
    return true;
}

bool PaintingRestoreWorkspace::placeImageAsLayer(const QString& filePath, QString* errorOut)
{
    if (filePath.isEmpty()) {
        return false;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const io::ImageDeviceLoadResult res = io::ImageCodecService::loadImageToDevice(filePath);
    if (!res.ok) {
        QApplication::restoreOverrideCursor();
        if (errorOut) {
            *errorOut = res.errorMessage;
        }
        return false;
    }

    const QString layerName = QFileInfo(filePath).completeBaseName();
    m_document->addRasterLayerFromDevice(layerName, res.device);
    QApplication::restoreOverrideCursor();
    return true;
}

void PaintingRestoreWorkspace::onOpenImage()
{
    if (hasActiveEditingProject()) {
        const QStringList paths = QFileDialog::getOpenFileNames(
            this, QStringLiteral("打开参考原图"), defaultDialogDirectory(), io::ImageCodecService::supportedOpenFilter());
        if (paths.isEmpty()) {
            return;
        }

        m_lastDialogDir = QFileInfo(paths.last()).absolutePath();
        QStringList failedErrors;
        for (const QString& path : paths) {
            QString err;
            if (!openReferenceImageFile(path, &err)) {
                failedErrors.append(QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), err));
            }
        }
        if (!failedErrors.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("打开参考原图失败"), failedErrors.join(QStringLiteral("\n")));
        }
        return;
    }

    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("打开图片"), defaultDialogDirectory(), io::ImageCodecService::supportedOpenFilter());
    if (path.isEmpty()) {
        return;
    }

    m_lastDialogDir = QFileInfo(path).absolutePath();
    QString err;
    if (!openImageFile(path, &err)) {
        QMessageBox::warning(this, QStringLiteral("打开图片失败"), err);
    }
}

bool PaintingRestoreWorkspace::openProjectFile(const QString& filePath, QString* errorOut)
{
    if (filePath.trimmed().isEmpty()) {
        return false;
    }

    closeColorRangeDialogIfOpen();
    if (auto* cloneTool = dynamic_cast<editor::CloneStampTool*>(m_toolManager->tool(editor::ToolId::CloneStamp))) {
        cloneTool->clearSource();
    }
    if (auto* healingTool = dynamic_cast<editor::SpotHealingTool*>(m_toolManager->tool(editor::ToolId::SpotHealing))) {
        healingTool->resetStrokeState();
    }
    onCancelAiRestore();
    onCancelAiMatting();
    onCancelHdRestore();
    onHdCompareOriginalChanged(false);
    m_lastHdResultLayerId = QUuid();
    m_lastAutoHdPrompt.clear();
    if (auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore))) {
        hdTool->setResultLayerId(QUuid());
        hdTool->setCustomPrompt(QString());
    }
    resetAiMattingSession(true);
    onAiCompareOriginalChanged(false);
    resetAutoColorState(true);
    m_lastAutoGeneratedPrompt.clear();
    m_lastAutoPromptBounds = QRect();
    m_lastAiResultLayerId = QUuid();
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->setResultLayerId(QUuid());
        aiTool->clearMask();
        aiTool->clearLastMask();
    }
    if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
        lassoTool && lassoTool->isTransforming()) {
        lassoTool->cancelTransform(m_toolManager->context());
    }

    doc::RestoredProjectState restored;
    QString err;
    const bool ok = runProjectIoOnWorker(
        this,
        QStringLiteral("打开项目"),
        QStringLiteral("正在读取并并行解码工程分块..."),
        [&](const io::ProjectProgressFn& progressFn) {
            return io::ProjectSerializer::loadProjectToState(filePath, restored, &err, progressFn);
        });
    if (!ok) {
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }

    clearReferenceCanvases();
    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    m_colorGradingHistogramDirty = true;

    // 同步恢复自动校色会话缓存（确保预览开关与强度条与文档一致）
    m_autoColorActiveLut = restored.autoColorPreview.lut;
    m_autoColorPreviewEnabled = restored.autoColorPreview.enabled;
    m_autoColorStrength = std::clamp(
        static_cast<int>(std::lround(restored.autoColorPreview.strength01 * 100.0f)), 0, 100);

    m_document->restoreProjectState(std::move(restored));
    onCancelAiMatting();
    resetAiMattingSession(true);
    syncAutoColorUi();
    syncColorGradingUi();
    refreshColorGradingHistogramIfActive();
    m_canvasViewport->fitToViewport();
    emit modifiedStateChanged(m_document->isModified());
    return true;
}

bool PaintingRestoreWorkspace::saveProjectToFile(
    const QString& filePath,
    io::SaveMode mode,
    QString* errorOut,
    io::ProjectSaveStats* statsOut)
{
    if (filePath.trimmed().isEmpty() || !m_document) {
        if (errorOut) {
            *errorOut = QStringLiteral("无效的工程保存路径。");
        }
        return false;
    }

    // 1. UI 线程 O(1) COW 零拷贝快照（< 2ms）
    const io::DocumentSaveSnapshot snapshot = io::ProjectSerializer::captureSnapshot(*m_document);

    // 2. 后台线程多线程高速压缩并流式落盘
    QString err;
    io::ProjectSaveStats localStats;
    std::shared_ptr<const void> updatedIndex;
    const QString dlgTitle = (mode == io::SaveMode::FullCompact)
        ? QStringLiteral("另存为项目")
        : QStringLiteral("保存项目");

    const bool ok = runProjectIoOnWorker(
        this,
        dlgTitle,
        QStringLiteral("正在高速保存工程分块..."),
        [&](const io::ProjectProgressFn& progressFn) {
            return io::ProjectSerializer::saveSnapshot(
                snapshot, filePath, mode, &err, &localStats, &updatedIndex, progressFn);
        });

    if (!ok) {
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }

    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    m_document->setStorageIndex(std::move(updatedIndex));
    m_document->setFilePath(filePath);
    m_document->markSaved();
    emit modifiedStateChanged(m_document->isModified());

    if (statsOut) {
        *statsOut = localStats;
    }
    return true;
}

void PaintingRestoreWorkspace::onOpenProject()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("打开项目"), defaultDialogDirectory(), io::ProjectSerializer::projectFileFilter());
    if (path.isEmpty()) {
        return;
    }

    QString err;
    if (!openProjectFile(path, &err)) {
        QMessageBox::warning(this, QStringLiteral("打开项目失败"), err);
    }
}

void PaintingRestoreWorkspace::onPlaceImageAsLayer()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("置入图片为新图层"), defaultDialogDirectory(), io::ImageCodecService::supportedOpenFilter());
    if (path.isEmpty()) {
        return;
    }

    m_lastDialogDir = QFileInfo(path).absolutePath();
    QString err;
    if (!placeImageAsLayer(path, &err)) {
        QMessageBox::warning(this, QStringLiteral("置入图片失败"), err);
    }
}

bool PaintingRestoreWorkspace::exportImageToFile(
    const QString& filePath,
    const io::ImageExportOptions& options,
    QString* errorOut,
    io::ImageExportStats* statsOut,
    bool* cancelledOut)
{
    if (cancelledOut) {
        *cancelledOut = false;
    }
    if (!m_document || filePath.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("无效的导出路径。");
        }
        return false;
    }

    // 1. UI 线程 O(1) COW 不可变快照（零整图拷贝）
    const io::ImageExportSnapshot snapshot = io::ImageExportService::captureSnapshot(*m_document, options.scope);
    if (snapshot.groups.empty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("当前导出范围无可见图像内容。");
        }
        return false;
    }

    // 2. 后台线程流式合成与编码落盘（支持延迟暗色进度窗与中途取消）
    QString err;
    io::ImageExportStats localStats;
    std::atomic<bool> cancelFlag{false};
    const bool ok = runProjectIoOnWorker(
        this,
        QStringLiteral("导出图像"),
        QStringLiteral("正在合成并编码图像..."),
        [&](const io::ProjectProgressFn& progressFn) {
            return io::ImageExportService::exportSnapshot(
                snapshot, filePath, options, &err, &localStats, progressFn, &cancelFlag);
        },
        &cancelFlag);

    if (cancelledOut) {
        *cancelledOut = cancelFlag.load(std::memory_order_acquire);
    }
    if (!ok) {
        if (errorOut) {
            *errorOut = err;
        }
        return false;
    }

    m_lastDialogDir = QFileInfo(filePath).absolutePath();
    if (statsOut) {
        *statsOut = localStats;
    }
    return true;
}

void PaintingRestoreWorkspace::onExportImage()
{
    if (!m_document->hasVisibleContent()) {
        QMessageBox::information(this, QStringLiteral("导出图像"), QStringLiteral("当前画布无可导出的内容。"));
        return;
    }

    // 若用户处于自由变换等未提交态，避免导出未落盘预览偏差：沿用文档实际状态
    io::ImageExportOptions initialOpts = m_lastExportOptions;
    initialOpts.dpi = m_document->dpi();
    initialOpts.outputSize = QSize();

    editor::ExportImageDialog dialog(*m_document, m_colorService->rgba(), initialOpts, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    io::ImageExportOptions opts = dialog.selectedOptions();
    m_lastExportOptions = opts;

    const QString initialPath = QDir(defaultDialogDirectory())
                                    .filePath(defaultDocumentBaseName()
                                              + QStringLiteral(".")
                                              + io::ImageExportService::defaultExtension(opts.format));
    QString selectedFilter = io::ImageExportService::fileDialogFilterForFormat(opts.format);
    QString path = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("导出图像"),
        initialPath,
        buildOrderedExportFilter(opts.format),
        &selectedFilter);
    if (path.isEmpty()) {
        return;
    }

    // 若用户在系统保存框中手动切换了后缀或过滤器，自动同步导出格式并补全后缀
    const QString typedExt = QFileInfo(path).suffix().toLower();
    if (!typedExt.isEmpty()) {
        opts.format = io::ImageExportService::formatFromFilePath(path, opts.format);
    } else {
        if (selectedFilter.contains(QStringLiteral("*.png"))) {
            opts.format = io::ExportImageFormat::Png;
        } else if (selectedFilter.contains(QStringLiteral("*.jpg"))) {
            opts.format = io::ExportImageFormat::Jpeg;
        } else if (selectedFilter.contains(QStringLiteral("*.webp"))) {
            opts.format = io::ExportImageFormat::Webp;
        } else if (selectedFilter.contains(QStringLiteral("*.bmp"))) {
            opts.format = io::ExportImageFormat::Bmp;
        } else if (selectedFilter.contains(QStringLiteral("*.tif"))) {
            opts.format = io::ExportImageFormat::Tiff;
        }
        path = io::ImageExportService::ensureMatchingExtension(path, opts.format);
    }
    m_lastExportOptions.format = opts.format;

    QString err;
    bool cancelled = false;
    const bool ok = exportImageToFile(path, opts, &err, nullptr, &cancelled);
    if (!ok && !cancelled) {
        QMessageBox::warning(this, QStringLiteral("导出图像失败"), formatSaveErrorMessage(err));
    }
}

void PaintingRestoreWorkspace::onSaveProject()
{
    if (m_document->filePath().isEmpty()) {
        onSaveProjectAs();
        return;
    }
    QString err;
    if (!saveProjectToFile(m_document->filePath(), io::SaveMode::Auto, &err)) {
        QMessageBox::warning(this, QStringLiteral("保存项目失败"), formatSaveErrorMessage(err));
    }
}

void PaintingRestoreWorkspace::onSaveProjectAs()
{
    const QString initialPath = QDir(defaultDialogDirectory())
                                    .filePath(defaultDocumentBaseName() + QStringLiteral(".yhproj"));
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("另存为"), initialPath,
        io::ProjectSerializer::projectFileFilter());
    if (path.isEmpty()) {
        return;
    }
    if (QFileInfo(path).suffix().isEmpty()) {
        path += QStringLiteral(".yhproj");
    }

    QString err;
    if (!saveProjectToFile(path, io::SaveMode::FullCompact, &err)) {
        QMessageBox::warning(this, QStringLiteral("另存为失败"), formatSaveErrorMessage(err));
    }
}

void PaintingRestoreWorkspace::onOpenCanvasSizeDialog()
{
    closeColorRangeDialogIfOpen();
    if (auto* cloneTool = dynamic_cast<editor::CloneStampTool*>(m_toolManager->tool(editor::ToolId::CloneStamp))) {
        cloneTool->clearSource();
    }
    if (auto* healingTool = dynamic_cast<editor::SpotHealingTool*>(m_toolManager->tool(editor::ToolId::SpotHealing))) {
        healingTool->resetStrokeState();
    }
    onCancelAiRestore();
    onCancelAiMatting();
    onCancelHdRestore();
    onHdCompareOriginalChanged(false);
    m_lastHdResultLayerId = QUuid();
    m_lastAutoHdPrompt.clear();
    if (auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore))) {
        hdTool->setResultLayerId(QUuid());
        hdTool->setCustomPrompt(QString());
    }
    resetAiMattingSession(true);
    onAiCompareOriginalChanged(false);
    m_lastAutoGeneratedPrompt.clear();
    m_lastAutoPromptBounds = QRect();
    m_lastAiResultLayerId = QUuid();
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->setResultLayerId(QUuid());
        aiTool->clearMask();
        aiTool->clearLastMask();
    }
    if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
        lassoTool && lassoTool->isTransforming()) {
        lassoTool->cancelTransform(m_toolManager->context());
    }
    editor::CanvasSizeDialog dialog(
        m_document->canvasSize(),
        m_document->dpi(),
        m_colorService->rgba(),
        this);

    if (dialog.exec() == QDialog::Accepted) {
        const QSize targetSize = dialog.resultSizePx();
        if (m_document->resizeCanvas(targetSize, dialog.selectedAnchor(), dialog.extensionColor())) {
            m_canvasViewport->fitToViewport();
            if (auto* cropTool = dynamic_cast<editor::CropTool*>(m_toolManager->tool(editor::ToolId::Crop));
                cropTool && m_toolManager->activeToolId() == editor::ToolId::Crop) {
                cropTool->resetCrop(m_toolManager->context());
            }
        }
    }
}

void PaintingRestoreWorkspace::closeColorRangeDialogIfOpen()
{
    if (m_colorRangeDialog) {
        m_colorRangeDialog->close();
    }
    if (m_canvasViewport) {
        m_canvasViewport->setCanvasColorSampleMode(false);
        m_canvasViewport->setCanvasPreviewOverlay(QImage());
    }
}

void PaintingRestoreWorkspace::onOpenColorRangeDialog()
{
    if (m_colorRangeDialog) {
        m_colorRangeDialog->raise();
        m_colorRangeDialog->activateWindow();
        return;
    }

    if (auto* lassoTool = dynamic_cast<editor::LassoTool*>(m_toolManager->tool(editor::ToolId::Lasso));
        lassoTool && lassoTool->isTransforming()) {
        lassoTool->cancelTransform(m_toolManager->context());
    }

    auto* dialog = new editor::ColorRangeDialog(*m_document, m_colorService->rgba(), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    dialog->setModal(false);
    m_colorRangeDialog = dialog;

    // 停靠在工作区偏右侧，留出中央画布便于直接用吸管点选任意细节
    if (QWidget* topWin = window()) {
        const QPoint topRight = topWin->mapToGlobal(QPoint(topWin->width(), 0));
        const int x = std::max(topWin->mapToGlobal(QPoint(0, 0)).x() + 24, topRight.x() - dialog->width() - 36);
        const int y = topRight.y() + 72;
        dialog->move(x, y);
    }

    m_canvasViewport->setCanvasColorSampleMode(true);

    connect(m_canvasViewport, &editor::CanvasViewport::canvasColorSampled,
            dialog, &editor::ColorRangeDialog::sampleFromCanvas);
    connect(dialog, &editor::ColorRangeDialog::canvasPreviewUpdated,
            m_canvasViewport, &editor::CanvasViewport::setCanvasPreviewOverlay);

    connect(dialog, &QDialog::accepted, this, [this, dialog]() {
        const algo::ColorRangeParams params = dialog->params();
        const algo::SelectionCombineMode combine = dialog->combineMode();
        QApplication::setOverrideCursor(Qt::WaitCursor);
        m_document->applyColorRangeSelection(params, combine);
        QApplication::restoreOverrideCursor();
    });

    auto cleanupCanvasSampling = [this]() {
        if (m_canvasViewport) {
            m_canvasViewport->setCanvasColorSampleMode(false);
            m_canvasViewport->setCanvasPreviewOverlay(QImage());
        }
    };
    connect(dialog, &QDialog::finished, this, [cleanupCanvasSampling](int) {
        cleanupCanvasSampling();
    });
    connect(dialog, &QObject::destroyed, this, cleanupCanvasSampling);

    dialog->show();
}

void PaintingRestoreWorkspace::onOpenPreferencesDialog()
{
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("aiConfigDialog"));
    dialog.setWindowTitle(QStringLiteral("AI 配置"));
    dialog.setMinimumWidth(560);

    const core::AppSettingsData current = core::AppSettings::instance().load();

    auto* rootLayout = new QVBoxLayout(&dialog);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(12);

    // 1. 火山引擎方舟 AI 模型配置分组（Seed VL + Seedream 5.5）
    auto* aiGroup = new QGroupBox(QStringLiteral("火山引擎方舟配置（Seed / Seedream 系列）"), &dialog);
    auto* aiForm = new QFormLayout(aiGroup);
    aiForm->setContentsMargins(12, 14, 12, 12);
    aiForm->setHorizontalSpacing(10);
    aiForm->setVerticalSpacing(10);

    auto* apiKeyEdit = new QLineEdit(current.arkApiKey, aiGroup);
    apiKeyEdit->setObjectName(QStringLiteral("aiSettingsApiKeyEdit"));
    apiKeyEdit->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    apiKeyEdit->setPlaceholderText(QStringLiteral("火山方舟 ARK API Key"));

    auto* promptModelCombo = new QComboBox(aiGroup);
    promptModelCombo->setObjectName(QStringLiteral("aiSettingsPromptModelCombo"));
    promptModelCombo->setEditable(true);
    promptModelCombo->addItem(QStringLiteral("doubao-seed-2-1-pro-260915"));
    promptModelCombo->setCurrentText(current.aiPromptModelName);

    auto* promptEndpointEdit = new QLineEdit(current.aiPromptApiEndpoint, aiGroup);
    promptEndpointEdit->setObjectName(QStringLiteral("aiSettingsPromptEndpointEdit"));
    promptEndpointEdit->setPlaceholderText(core::AppSettingsData::defaultAiPromptApiEndpoint());

    auto* modelCombo = new QComboBox(aiGroup);
    modelCombo->setObjectName(QStringLiteral("aiSettingsModelCombo"));
    modelCombo->setEditable(true);
    modelCombo->addItem(QStringLiteral("doubao-seedream-5-5-261028"));
    modelCombo->setCurrentText(current.aiModelName);

    auto* endpointEdit = new QLineEdit(current.aiApiEndpoint, aiGroup);
    endpointEdit->setObjectName(QStringLiteral("aiSettingsEndpointEdit"));
    endpointEdit->setPlaceholderText(core::AppSettingsData::defaultAiApiEndpoint());

    connect(modelCombo, &QComboBox::currentTextChanged, &dialog, [endpointEdit](const QString& text) {
        const QString mLower = text.trimmed().toLower();
        const QString curEp = endpointEdit->text().trimmed();
        const QString bytePlusEp = QStringLiteral("https://ark.ap-southeast.bytepluses.com/api/v3/images/generations");
        const bool isDefaultEp = curEp.isEmpty()
            || curEp == core::AppSettingsData::defaultAiApiEndpoint()
            || curEp == bytePlusEp;
        if (!isDefaultEp) {
            return;
        }
        if (mLower.startsWith(QStringLiteral("dola-"))) {
            endpointEdit->setText(bytePlusEp);
        } else if (mLower.contains(QStringLiteral("seedream")) || mLower.startsWith(QStringLiteral("doubao-"))) {
            endpointEdit->setText(core::AppSettingsData::defaultAiApiEndpoint());
        }
    });

    auto* timeoutSpin = new QSpinBox(aiGroup);
    timeoutSpin->setObjectName(QStringLiteral("aiSettingsTimeoutSpin"));
    timeoutSpin->setRange(15, 300);
    timeoutSpin->setSingleStep(15);
    timeoutSpin->setSuffix(QStringLiteral(" 秒"));
    timeoutSpin->setValue(current.aiTimeoutSeconds);

    auto* resetDefaultBtn = new QPushButton(QStringLiteral("恢复默认配置"), aiGroup);
    resetDefaultBtn->setProperty("role", QStringLiteral("dialogSecondary"));
    resetDefaultBtn->setCursor(Qt::PointingHandCursor);
    connect(
        resetDefaultBtn,
        &QPushButton::clicked,
        &dialog,
        [promptModelCombo, promptEndpointEdit, modelCombo, endpointEdit, timeoutSpin]() {
            promptModelCombo->setCurrentText(core::AppSettingsData::defaultAiPromptModelName());
            promptEndpointEdit->setText(core::AppSettingsData::defaultAiPromptApiEndpoint());
            modelCombo->setCurrentText(core::AppSettingsData::defaultAiModelName());
            endpointEdit->setText(core::AppSettingsData::defaultAiApiEndpoint());
            timeoutSpin->setValue(120);
        });

    auto* noteLbl = new QLabel(
        QStringLiteral("书画「自动修复」统一使用火山引擎方舟 Seed / Seedream 系列模型：留空提示词时先由 VL 模型分析画面生成修复指令，"
                       "再交由 Seedream 执行修复；手动填写提示词则直接修复。全应用共用同一个火山方舟 ARK API Key。"),
        aiGroup);
    noteLbl->setObjectName(QStringLiteral("aiConfigNoteLabel"));
    noteLbl->setWordWrap(true);

    aiForm->addRow(QStringLiteral("火山方舟 API Key："), apiKeyEdit);
    aiForm->addRow(QStringLiteral("提示词 VL 模型："), promptModelCombo);
    aiForm->addRow(QStringLiteral("VL 接口地址："), promptEndpointEdit);
    aiForm->addRow(QStringLiteral("图像修复模型："), modelCombo);
    aiForm->addRow(QStringLiteral("修复接口地址："), endpointEdit);
    aiForm->addRow(QStringLiteral("请求超时时间："), timeoutSpin);
    aiForm->addRow(QString(), resetDefaultBtn);
    aiForm->addRow(noteLbl);
    rootLayout->addWidget(aiGroup);

    // 2. 本地性能分组
    auto* perfGroup = new QGroupBox(QStringLiteral("本地性能设置"), &dialog);
    auto* perfForm = new QFormLayout(perfGroup);
    perfForm->setContentsMargins(12, 14, 12, 12);
    perfForm->setHorizontalSpacing(10);

    auto* memSpin = new QSpinBox(perfGroup);
    memSpin->setObjectName(QStringLiteral("aiSettingsMemorySpin"));
    memSpin->setRange(256, 32768);
    memSpin->setSingleStep(256);
    memSpin->setSuffix(QStringLiteral(" MB"));
    memSpin->setValue(current.memoryBudgetMb);
    perfForm->addRow(QStringLiteral("分块内存上限："), memSpin);
    rootLayout->addWidget(perfGroup);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    if (auto* okBtn = buttons->button(QDialogButtonBox::Ok)) {
        okBtn->setText(QStringLiteral("确定"));
        okBtn->setProperty("role", QStringLiteral("dialogPrimary"));
        okBtn->setCursor(Qt::PointingHandCursor);
    }
    if (auto* cancelBtn = buttons->button(QDialogButtonBox::Cancel)) {
        cancelBtn->setText(QStringLiteral("取消"));
        cancelBtn->setProperty("role", QStringLiteral("dialogSecondary"));
        cancelBtn->setCursor(Qt::PointingHandCursor);
    }
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    rootLayout->addWidget(buttons);

    dialog.setStyleSheet(QStringLiteral(R"(
        QDialog#aiConfigDialog {
            background-color: #2B2B2B;
            color: #E0E0E0;
        }
        QGroupBox {
            color: #D8D8D8;
            border: 1px solid #444444;
            border-radius: 4px;
            margin-top: 10px;
            padding-top: 6px;
            font-size: 12px;
            font-weight: 600;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            left: 10px;
            padding: 0 5px;
        }
        QLabel {
            color: #D2D2D2;
            font-size: 12px;
            background: transparent;
        }
        QLabel#aiConfigNoteLabel {
            color: #9A9A9A;
            font-size: 11px;
        }
        QLineEdit, QSpinBox, QComboBox {
            background-color: #222222;
            color: #E6E6E6;
            border: 1px solid #4E4E4E;
            border-radius: 3px;
            padding: 4px 7px;
            font-size: 12px;
            selection-background-color: #3E5A78;
        }
        QLineEdit:focus, QSpinBox:focus, QComboBox:focus {
            border: 1px solid #5294E2;
        }
        QComboBox QAbstractItemView {
            background-color: #222222;
            color: #E6E6E6;
            selection-background-color: #3E5A78;
        }
        QPushButton[role="dialogPrimary"] {
            background-color: #3E5A78;
            color: #F0F0F0;
            border: 1px solid #527CA8;
            border-radius: 4px;
            padding: 5px 16px;
            font-size: 12px;
            min-width: 68px;
        }
        QPushButton[role="dialogPrimary"]:hover {
            background-color: #496B8F;
        }
        QPushButton[role="dialogSecondary"] {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 4px;
            padding: 5px 12px;
            font-size: 12px;
            min-width: 68px;
        }
        QPushButton[role="dialogSecondary"]:hover {
            background-color: #484848;
        }
    )"));

    if (dialog.exec() == QDialog::Accepted) {
        core::AppSettingsData next = current;
        next.arkApiKey = apiKeyEdit->text().trimmed();
        next.aiPromptApiEndpoint = promptEndpointEdit->text().trimmed().isEmpty()
            ? core::AppSettingsData::defaultAiPromptApiEndpoint()
            : promptEndpointEdit->text().trimmed();
        next.aiPromptModelName = promptModelCombo->currentText().trimmed().isEmpty()
            ? core::AppSettingsData::defaultAiPromptModelName()
            : promptModelCombo->currentText().trimmed();
        next.aiApiEndpoint = endpointEdit->text().trimmed().isEmpty()
            ? core::AppSettingsData::defaultAiApiEndpoint()
            : endpointEdit->text().trimmed();
        next.aiModelName = modelCombo->currentText().trimmed().isEmpty()
            ? core::AppSettingsData::defaultAiModelName()
            : modelCombo->currentText().trimmed();
        next.aiTimeoutSeconds = timeoutSpin->value();
        next.memoryBudgetMb = memSpin->value();
        core::AppSettings::instance().save(next);
        syncAiSettingsFromStore();
    }
}

bool PaintingRestoreWorkspace::isAiRestorePipelineBusy() const
{
    const bool vlBusy = m_aiPromptProvider && m_aiPromptProvider->isBusy();
    const bool editBusy = m_aiProvider && m_aiProvider->isBusy();
    return m_pendingAiJob.active || m_aiWorkerBusy || vlBusy || editBusy;
}

int PaintingRestoreWorkspace::mapClusterProgressPercent(int clusterSubPercent) const
{
    const int sub = std::clamp(clusterSubPercent, 0, 100);
    const std::size_t total = std::max<std::size_t>(1U, m_pendingAiJob.clusters.size());
    if (total <= 1U) {
        return sub;
    }
    const std::size_t idx = std::min(m_pendingAiJob.currentClusterIdx, total - 1U);
    return std::clamp(static_cast<int>((idx * 100U + static_cast<std::size_t>(sub)) / total), 1, 99);
}

QString PaintingRestoreWorkspace::formatClusterStatusPrefix(const QString& text) const
{
    const std::size_t total = m_pendingAiJob.clusters.size();
    if (total <= 1U) {
        return text;
    }
    const std::size_t cur = std::min(m_pendingAiJob.currentClusterIdx + 1U, total);
    return QStringLiteral("[分块 %1/%2] %3").arg(cur).arg(total).arg(text);
}

void PaintingRestoreWorkspace::onAiCompareOriginalChanged(bool active)
{
    if (!m_document) {
        return;
    }
    if (active) {
        if (m_lastAiResultLayerId.isNull() || m_aiCompareHidLayer) {
            return;
        }
        auto node = m_document->findNode(m_lastAiResultLayerId);
        if (node && node->isVisible()) {
            m_aiCompareHidLayer = true;
            m_document->previewNodeVisible(m_lastAiResultLayerId, false);
        }
        return;
    }

    if (m_aiCompareHidLayer) {
        m_aiCompareHidLayer = false;
        if (!m_lastAiResultLayerId.isNull()) {
            m_document->previewNodeVisible(m_lastAiResultLayerId, true);
        }
    }
}

void PaintingRestoreWorkspace::syncAiResultLayerAvailability()
{
    if (m_lastAiResultLayerId.isNull() || !m_document) {
        return;
    }
    if (!m_document->findNode(m_lastAiResultLayerId)) {
        m_aiCompareHidLayer = false;
        m_lastAiResultLayerId = QUuid();
        if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
            aiTool->setResultLayerId(QUuid());
        }
    }
}

void PaintingRestoreWorkspace::dispatchAiRestoreStage2(const QString& prompt)
{
    if (!m_pendingAiJob.active || m_pendingAiJob.roiImageBytes.isEmpty()) {
        onCancelAiRestore();
        return;
    }

    // Seedream 5.5 采用纯净单图编辑模式（仅传干净原画 ROI，不传彩色标记图，彻底杜绝洋红污染与双图定位偏移）
    const QString finalPrompt = prepareSingleImageEditPrompt(prompt, m_pendingAiJob.needVlPrompt);
    appendDebugLogLine(
        m_pendingAiJob.debugDumpDir,
        QStringLiteral("[Cluster %1/%2 Stage2 Seedream Single-Image Prompt]\n%3\n")
            .arg(m_pendingAiJob.currentClusterIdx + 1U)
            .arg(std::max<std::size_t>(1U, m_pendingAiJob.clusters.size()))
            .arg(finalPrompt));

    ai::AiRestoreRequest req;
    req.roiImagePng = std::move(m_pendingAiJob.roiImageBytes);
    req.roiImageMimeType = m_pendingAiJob.roiImageMime;
    m_pendingAiJob.roiImageBytes.clear();
    req.roiBounds = m_pendingAiJob.activeCluster.roiCanvasRect;
    req.apiImageSize = m_pendingAiJob.activeCluster.apiImageSize;
    req.prompt = finalPrompt;
    req.strength = 0.85f;

    m_aiProvider->submitRestore(req);
}

void PaintingRestoreWorkspace::onAnalyzeAiRestorePrompt()
{
    startAiRestoreJob(true);
}

void PaintingRestoreWorkspace::onExecuteAiRestore()
{
    startAiRestoreJob(false);
}

bool PaintingRestoreWorkspace::startAiRestoreJob(bool promptOnly)
{
    if (!m_document || !m_aiProvider || !m_aiPromptProvider || isAiRestorePipelineBusy()) {
        return false;
    }
    if (isHdRestorePipelineBusy()) {
        if (m_inspector) {
            m_inspector->setAiStatusMessage(QStringLiteral("当前有「高清修复」任务正在执行，请等待完成或取消后再试"), true);
        }
        return false;
    }

    auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore));
    if (!aiTool) {
        return false;
    }

    // 若当前处于「对比原图」状态先恢复，防止底层采样遗漏
    if (aiTool->isComparingOriginal()) {
        aiTool->setComparingOriginal(false);
    }

    // 若尚未手动框选/涂抹但文档有活动选区，自动载入当前选区为待修复区域
    if (!aiTool->hasMask() && !m_document->selection()->isEmpty()) {
        aiTool->loadMaskFromDocumentSelection(*m_document);
    }

    if (!aiTool->hasMask()) {
        const QString msg = (aiTool->selectionMode() == editor::AiRestoreSelectionMode::Box)
            ? QStringLiteral("请先在画布上拖拽框选需要 AI 修复的区域")
            : QStringLiteral("请先用画笔在画布上涂抹需要 AI 修复的区域");
        aiTool->setStatusHint(msg);
        m_inspector->setAiStatusMessage(msg, true);
        return false;
    }

    if (!m_document->hasVisibleContent()) {
        const QString msg = QStringLiteral("当前画布无可见书画内容，无法执行 AI 修复");
        aiTool->setStatusHint(msg);
        m_inspector->setAiStatusMessage(msg, true);
        return false;
    }

    if (!promptOnly && !aiTool->outputToNewLayer() && !m_document->canPaintOnActiveLayer()) {
        const QString msg = QStringLiteral("当前图层已锁定或非栅格图层：请解锁或切换为「融合到新建图层」");
        aiTool->setStatusHint(msg);
        m_inspector->setAiStatusMessage(msg, true);
        return false;
    }

    const QString userPrompt = aiTool->customPrompt().trimmed();
    const bool needVlPrompt = promptOnly || userPrompt.isEmpty();

    auto isLocalHost = [](const QString& endpointUrl) {
        const QString hostLower = QUrl(endpointUrl.trimmed()).host().trimmed().toLower();
        return hostLower == QStringLiteral("127.0.0.1")
            || hostLower == QStringLiteral("localhost")
            || hostLower == QStringLiteral("::1");
    };

    const ai::AiEndpointConfig editCfg = m_aiProvider->config();
    if (!promptOnly && editCfg.apiKey.trimmed().isEmpty() && !isLocalHost(editCfg.endpointUrl)) {
        const QString msg = QStringLiteral("请先在「AI 配置」中填写火山方舟 ARK API Key");
        aiTool->setStatusHint(msg);
        m_inspector->setAiStatusMessage(msg, true);
        return false;
    }
    if (needVlPrompt) {
        const ai::AiRestorePromptConfig promptCfg = m_aiPromptProvider->config();
        if (promptCfg.apiKey.trimmed().isEmpty() && !isLocalHost(promptCfg.endpointUrl)) {
            const QString msg = QStringLiteral("请先在「AI 配置」中填写火山方舟 ARK API Key");
            aiTool->setStatusHint(msg);
            m_inspector->setAiStatusMessage(msg, true);
            return false;
        }
    }

    const QRect canvasRect(QPoint(0, 0), m_document->canvasSize());
    const QRect maskBounds = aiTool->maskBounds().intersected(canvasRect);
    auto maskSnapshot = aiTool->maskDeviceSnapshot();
    if (maskBounds.isEmpty() || !maskSnapshot) {
        return false;
    }

    const bool isBoxMode = (aiTool->selectionMode() == editor::AiRestoreSelectionMode::Box);
    std::vector<QRect> clusters;
    if (isBoxMode) {
        clusters.push_back(maskBounds);
    } else {
        // 涂抹模式执行 1GB 大图安全的稀疏连通域聚类拆分：相距较远的多处涂抹自动拆为独立局部小块依次修复
        clusters = editor::AiRestoreTool::computeMaskClusters(*maskSnapshot, maskBounds, m_document->canvasSize());
        if (clusters.empty()) {
            clusters.push_back(maskBounds);
        }
    }
    if (promptOnly && clusters.size() > 1U) {
        clusters.resize(1U);
    }

    QString debugDumpDir;
    const QString debugRoot = qEnvironmentVariable("YUNHUA_AI_DEBUG_DIR").trimmed();
    if (!debugRoot.isEmpty()) {
        const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));
        QDir dir(debugRoot);
        const QString subName = QStringLiteral("painting_%1").arg(stamp);
        if (dir.mkpath(subName)) {
            debugDumpDir = dir.filePath(subName);
            appendDebugLogLine(
                debugDumpDir,
                QStringLiteral("canvas=%1x%2 | mode=%3 | clusters=%4 | intent=%5 | promptOnly=%6\n")
                    .arg(m_document->canvasSize().width())
                    .arg(m_document->canvasSize().height())
                    .arg(isBoxMode ? QStringLiteral("box") : QStringLiteral("brush"))
                    .arg(clusters.size())
                    .arg(static_cast<int>(aiTool->restoreIntent()))
                    .arg(promptOnly ? 1 : 0));
        }
    }

    const QString modelName = editCfg.model.trimmed().isEmpty()
        ? core::AppSettingsData::defaultAiModelName()
        : editCfg.model.trimmed();

    ++m_aiJobToken;
    m_aiCancelFlag = std::make_shared<std::atomic<bool>>(false);

    m_pendingAiJob = PendingAiJob{};
    m_pendingAiJob.active = true;
    m_pendingAiJob.promptOnly = promptOnly;
    m_pendingAiJob.isBoxMode = isBoxMode;
    m_pendingAiJob.outputToNewLayer = aiTool->outputToNewLayer();
    m_pendingAiJob.opacity01 = static_cast<float>(aiTool->opacity()) / 100.0f;
    m_pendingAiJob.userFeatherRadiusPx = aiTool->featherRadius();
    m_pendingAiJob.seamlessColorMatch = aiTool->seamlessColorMatch();
    m_pendingAiJob.intent = aiTool->restoreIntent();
    m_pendingAiJob.userPrompt = userPrompt;
    m_pendingAiJob.needVlPrompt = needVlPrompt;
    m_pendingAiJob.modelName = modelName;
    m_pendingAiJob.canvasSize = m_document->canvasSize();
    m_pendingAiJob.maskSnapshot = std::move(maskSnapshot);
    m_pendingAiJob.clusters = std::move(clusters);
    m_pendingAiJob.currentClusterIdx = 0;
    m_pendingAiJob.debugDumpDir = debugDumpDir;

    startCurrentAiClusterPrep();
    return true;
}

void PaintingRestoreWorkspace::startCurrentAiClusterPrep()
{
    if (!m_pendingAiJob.active || !m_document || !m_pendingAiJob.maskSnapshot) {
        onCancelAiRestore();
        return;
    }
    if (m_pendingAiJob.currentClusterIdx >= m_pendingAiJob.clusters.size()) {
        finishAiRestoreBatch();
        return;
    }

    auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore));
    const QRect clusterBounds = m_pendingAiJob.clusters[m_pendingAiJob.currentClusterIdx];
    const editor::AiRestoreSelectionMode selMode = m_pendingAiJob.isBoxMode
        ? editor::AiRestoreSelectionMode::Box
        : editor::AiRestoreSelectionMode::Brush;

    const QRect roiRect = editor::AiRestoreTool::computeExpandedContextRoi(
        clusterBounds, m_document->canvasSize(), selMode);
    if (roiRect.isEmpty()) {
        onCancelAiRestore();
        return;
    }

    const doc::SampleScope sampleScope = m_pendingAiJob.outputToNewLayer
        ? doc::SampleScope::AllLayers
        : doc::SampleScope::CurrentAndBelow;
    doc::CompositeBuffer origComp = m_document->projection()->compositeSampleRegion(
        *m_document,
        sampleScope,
        m_document->activeGroupId(),
        m_document->activeLayerId(),
        roiRect);
    if (origComp.isEmpty()) {
        const QString msg = QStringLiteral("提取修复区域图像上下文失败");
        onCancelAiRestore();
        if (aiTool) aiTool->setStatusHint(msg);
        if (m_inspector) m_inspector->setAiStatusMessage(msg, true);
        return;
    }

    const int roiW = roiRect.width();
    const int roiH = roiRect.height();
    const int roiStride = roiW * 4;
    const std::size_t roiBytes = static_cast<std::size_t>(roiW) * static_cast<std::size_t>(roiH) * 4U;

    // 读取当前分块的隔离蒙版：屏蔽超出 clusterBounds 的其他远端分块像素，避免邻近 ROI 重叠干扰
    std::vector<std::uint8_t> maskAlpha(static_cast<std::size_t>(roiW) * static_cast<std::size_t>(roiH), 0);
    m_pendingAiJob.maskSnapshot->readRect(roiRect, maskAlpha.data(), roiW);
    if (!m_pendingAiJob.isBoxMode && m_pendingAiJob.clusters.size() > 1U) {
        const QRect localKeep = clusterBounds.intersected(roiRect).translated(-roiRect.topLeft());
        for (int y = 0; y < roiH; ++y) {
            std::uint8_t* row = maskAlpha.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(roiW);
            if (y < localKeep.top() || y > localKeep.bottom()) {
                std::memset(row, 0, static_cast<std::size_t>(roiW));
                continue;
            }
            for (int x = 0; x < roiW; ++x) {
                if (x < localKeep.left() || x > localKeep.right()) {
                    row[x] = 0;
                }
            }
        }
    }

    // 融合到当前图层时预先快照当前图层底图，供后台工作线程零阻塞融合
    std::vector<std::uint8_t> dstBaseBuf(roiBytes, 0);
    if (!m_pendingAiJob.outputToNewLayer) {
        auto group = m_document->activeGroup();
        auto layer = m_document->activeLayer();
        if (group && layer && layer->type() == doc::LayerType::Raster) {
            const auto* activeRaster = static_cast<const doc::RasterLayer*>(layer.get());
            const QPoint totalOffset = group->offset() + activeRaster->offset();
            activeRaster->paintDeviceForRead()->readRect(roiRect.translated(-totalOffset), dstBaseBuf.data(), roiStride);
        }
    }

    const QSize apiSize = computeSeedreamApiImageSize(roiRect.size());
    const QRect normMaskBox = computeNormalizedMaskBox1000(clusterBounds, roiRect);
    const int autoFeatherMin = m_pendingAiJob.isBoxMode ? 4 : 3;
    const int autoFeatherMax = m_pendingAiJob.isBoxMode ? 12 : 8;
    const int effectiveFeather = (m_pendingAiJob.userFeatherRadiusPx > 0)
        ? m_pendingAiJob.userFeatherRadiusPx
        : std::clamp(std::min(clusterBounds.width(), clusterBounds.height()) / 12, autoFeatherMin, autoFeatherMax);

    MediumContextMipSnapshot ctxSnap;
    if (m_pendingAiJob.needVlPrompt) {
        ctxSnap = captureMediumContextMipSnapshot(*m_document, roiRect);
    }

    m_pendingAiJob.activeCluster = AiClusterTask{
        clusterBounds,
        roiRect,
        apiSize,
        normMaskBox,
        effectiveFeather,
        origComp.pixels,
        std::move(dstBaseBuf),
        maskAlpha,
    };

    const QString prepText = formatClusterStatusPrefix(QStringLiteral("正在后台预处理并编码高清修复区域..."));
    const int prepPct = mapClusterProgressPercent(3);
    if (aiTool) {
        aiTool->setBusyState(true, QStringLiteral("%1 (%2%)").arg(prepText).arg(prepPct));
    }
    if (m_inspector) {
        m_inspector->setAiBusyState(true, prepPct, prepText);
    }

    // 后台工作线程执行重采样、定位高亮绘制、中景图绘制与 PNG/JPEG 编码，3K 大图全程不阻塞主界面
    const std::uint64_t jobToken = m_aiJobToken;
    auto cancelFlag = m_aiCancelFlag;
    QPointer<PaintingRestoreWorkspace> self(this);
    const bool promptOnly = m_pendingAiJob.promptOnly;
    const bool needVlPrompt = m_pendingAiJob.needVlPrompt;
    const bool isBoxMode = m_pendingAiJob.isBoxMode;
    const QString debugDumpDir = m_pendingAiJob.debugDumpDir;
    const std::size_t clusterIdx = m_pendingAiJob.currentClusterIdx;
    auto origPixelsCopy = std::move(origComp.pixels);

    m_aiWorkerBusy = true;
    std::thread([self, jobToken, cancelFlag, promptOnly, needVlPrompt, isBoxMode,
                 debugDumpDir, clusterIdx, roiRect, clusterBounds, apiSize, normMaskBox,
                 origPixelsCopy = std::move(origPixelsCopy),
                 maskAlpha = std::move(maskAlpha),
                 ctxSnap = std::move(ctxSnap)]() mutable {
        struct PrepResult {
            bool ok = false;
            QByteArray roiPayload;
            QString roiMime;
            QByteArray vlCleanBytes;
            QString vlCleanMime;
            QByteArray vlMarkedBytes;
            QString vlMarkedMime;
            QByteArray vlCtxBytes;
            QRect normCtxRoiBox;
        };
        PrepResult res;

        auto cancelled = [&]() {
            return !cancelFlag || cancelFlag->load(std::memory_order_acquire);
        };

        if (!cancelled()) {
            QImage origRoiImg(roiRect.size(), QImage::Format_RGB888);
            origRoiImg.fill(QColor(245, 240, 228));
            {
                const QImage premul(
                    origPixelsCopy.data(),
                    roiRect.width(),
                    roiRect.height(),
                    roiRect.width() * 4,
                    QImage::Format_RGBA8888_Premultiplied);
                QPainter p(&origRoiImg);
                p.drawImage(0, 0, premul);
            }

            const QImage apiCleanImg = (origRoiImg.size() == apiSize)
                ? origRoiImg
                : resizeImageHighQuality(origRoiImg, apiSize).convertToFormat(QImage::Format_RGB888);

            if (!cancelled() && !promptOnly) {
                constexpr int kSeedreamMaxImageBytes = 7 * 1024 * 1024;
                res.roiMime = QStringLiteral("image/png");
                res.roiPayload = encodeImageForArkPayload(apiCleanImg, kSeedreamMaxImageBytes, &res.roiMime);
            }

            QImage vlMarkedImg;
            QImage vlContextImg;
            if (!cancelled() && needVlPrompt) {
                vlMarkedImg = buildVlTargetHighlightImage(apiCleanImg, maskAlpha, roiRect, clusterBounds, isBoxMode);
                vlContextImg = renderMediumContextThumbnailFromSnapshot(ctxSnap, roiRect, &res.normCtxRoiBox);

                QImage vlCleanImg = apiCleanImg;
                const int apiMaxSide = std::max(apiCleanImg.width(), apiCleanImg.height());
                if (apiMaxSide > 1536) {
                    const double s = 1536.0 / static_cast<double>(apiMaxSide);
                    const QSize vlSize(
                        std::max(64, static_cast<int>(std::lround(apiCleanImg.width() * s))),
                        std::max(64, static_cast<int>(std::lround(apiCleanImg.height() * s))));
                    vlCleanImg = resizeImageHighQuality(apiCleanImg, vlSize).convertToFormat(QImage::Format_RGB888);
                    vlMarkedImg = resizeImageHighQuality(vlMarkedImg, vlSize).convertToFormat(QImage::Format_RGB888);
                }

                constexpr int kVlMaxImageBytes = 4 * 1024 * 1024;
                res.vlCleanMime = QStringLiteral("image/png");
                res.vlCleanBytes = encodeImageForArkPayload(vlCleanImg, kVlMaxImageBytes, &res.vlCleanMime);
                res.vlMarkedMime = QStringLiteral("image/png");
                res.vlMarkedBytes = encodeImageForArkPayload(vlMarkedImg, kVlMaxImageBytes, &res.vlMarkedMime);

                if (!vlContextImg.isNull()) {
                    QBuffer buf(&res.vlCtxBytes);
                    buf.open(QIODevice::WriteOnly);
                    vlContextImg.save(&buf, "JPEG", 85);
                }
            }

            if (!cancelled() && !debugDumpDir.isEmpty()) {
                const QString pfx = (clusterIdx > 0U)
                    ? QStringLiteral("c%1_").arg(clusterIdx + 1U)
                    : QString();
                origRoiImg.save(QDir(debugDumpDir).filePath(pfx + QStringLiteral("01_orig_roi.png")), "PNG");
                apiCleanImg.save(QDir(debugDumpDir).filePath(pfx + QStringLiteral("02_api_clean_roi.png")), "PNG");
                if (!vlMarkedImg.isNull()) {
                    vlMarkedImg.save(QDir(debugDumpDir).filePath(pfx + QStringLiteral("03_vl_target_highlight.png")), "PNG");
                }
                if (!vlContextImg.isNull()) {
                    vlContextImg.save(QDir(debugDumpDir).filePath(pfx + QStringLiteral("03b_vl_medium_context.jpg")), "JPEG", 85);
                }
                appendDebugLogLine(
                    debugDumpDir,
                    QStringLiteral("[Cluster %1] roi=(%2,%3 %4x%5) | target=(%6,%7 %8x%9) | normBox1000=[%10,%11,%12,%13] | apiSize=%14x%15 | hasCtx=%16\n")
                        .arg(clusterIdx + 1U)
                        .arg(roiRect.left()).arg(roiRect.top()).arg(roiRect.width()).arg(roiRect.height())
                        .arg(clusterBounds.left()).arg(clusterBounds.top()).arg(clusterBounds.width()).arg(clusterBounds.height())
                        .arg(normMaskBox.left()).arg(normMaskBox.top()).arg(normMaskBox.right()).arg(normMaskBox.bottom())
                        .arg(apiSize.width()).arg(apiSize.height())
                        .arg(vlContextImg.isNull() ? 0 : 1));
            }

            res.ok = !cancelled() && (promptOnly || !res.roiPayload.isEmpty());
        }

        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, jobToken, cancelFlag, res = std::move(res)]() mutable {
                if (!self) {
                    return;
                }
                if (jobToken != self->m_aiJobToken || !self->m_pendingAiJob.active
                    || !cancelFlag || cancelFlag->load(std::memory_order_acquire)) {
                    return;
                }
                self->m_aiWorkerBusy = false;
                auto* tool = dynamic_cast<editor::AiRestoreTool*>(
                    self->m_toolManager->tool(editor::ToolId::AiAutoRestore));

                if (!res.ok) {
                    const QString err = QStringLiteral("预处理修复区域图像失败");
                    self->onCancelAiRestore();
                    if (tool) tool->setStatusHint(err);
                    if (self->m_inspector) self->m_inspector->setAiStatusMessage(err, true);
                    return;
                }

                self->m_pendingAiJob.roiImageBytes = std::move(res.roiPayload);
                self->m_pendingAiJob.roiImageMime = res.roiMime;

                if (!self->m_pendingAiJob.needVlPrompt) {
                    const QString startText = self->formatClusterStatusPrefix(
                        QStringLiteral("正在提交纯净局部原图至 %1...").arg(self->m_pendingAiJob.modelName));
                    const int pct = self->mapClusterProgressPercent(8);
                    if (tool) tool->setBusyState(true, QStringLiteral("%1 (%2%)").arg(startText).arg(pct));
                    if (self->m_inspector) self->m_inspector->setAiBusyState(true, pct, startText);
                    self->dispatchAiRestoreStage2(self->m_pendingAiJob.userPrompt);
                    return;
                }

                const QString startText = self->m_pendingAiJob.promptOnly
                    ? QStringLiteral("正在调用 VL 模型分析画面并生成修复提示词...")
                    : self->formatClusterStatusPrefix(QStringLiteral("步骤 1/2：正在调用 VL 模型分析选区并生成修复指令..."));
                const int pct = self->mapClusterProgressPercent(6);
                if (tool) tool->setBusyState(true, QStringLiteral("%1 (%2%)").arg(startText).arg(pct));
                if (self->m_inspector) self->m_inspector->setAiBusyState(true, pct, startText);

                ai::AiRestorePromptRequest promptReq;
                promptReq.imageBytes = std::move(res.vlCleanBytes);
                promptReq.mimeType = res.vlCleanMime;
                promptReq.markedImageBytes = std::move(res.vlMarkedBytes);
                promptReq.markedMimeType = res.vlMarkedMime;
                promptReq.contextImageBytes = std::move(res.vlCtxBytes);
                promptReq.contextMimeType = QStringLiteral("image/jpeg");
                promptReq.normalizedContextRoiBox1000 = res.normCtxRoiBox;
                promptReq.scene = ai::RestorePromptScene::LocalInpaint;
                promptReq.intent = self->m_pendingAiJob.intent;
                promptReq.singleImageEditTarget = true;
                promptReq.enableReasoning = true;
                promptReq.normalizedMaskBox1000 = self->m_pendingAiJob.activeCluster.normMaskBox1000;
                if (self->m_pendingAiJob.promptOnly && !self->m_pendingAiJob.userPrompt.isEmpty()) {
                    promptReq.userGuidance = self->m_pendingAiJob.userPrompt;
                }
                self->m_aiPromptProvider->submitGeneratePrompt(promptReq);
            },
            Qt::QueuedConnection);
    }).detach();
}

void PaintingRestoreWorkspace::onCancelAiRestore()
{
    ++m_aiJobToken;
    if (m_aiCancelFlag) {
        m_aiCancelFlag->store(true, std::memory_order_release);
    }
    m_aiWorkerBusy = false;
    m_pendingAiJob = PendingAiJob{};
    if (m_aiPromptProvider && m_aiPromptProvider->isBusy()) {
        m_aiPromptProvider->cancelCurrent();
    }
    if (m_aiProvider && m_aiProvider->isBusy()) {
        m_aiProvider->cancelCurrent();
    }
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->setBusyState(false);
    }
    if (m_inspector) {
        m_inspector->setAiBusyState(false);
    }
}

void PaintingRestoreWorkspace::onAiPromptProgress(int percent, const QString& statusText)
{
    if (m_pendingHdJob.active) {
        onHdPromptProgress(percent, statusText);
        return;
    }
    if (!m_pendingAiJob.active) {
        return;
    }
    const int clusterPct = m_pendingAiJob.promptOnly
        ? std::clamp(percent, 5, 98)
        : (6 + (std::clamp(percent, 0, 100) * 34) / 100);
    const int mappedPct = mapClusterProgressPercent(clusterPct);
    const QString rawText = m_pendingAiJob.promptOnly
        ? (statusText.trimmed().isEmpty() ? QStringLiteral("正在分析画面并生成修复提示词...") : statusText.trimmed())
        : (statusText.trimmed().isEmpty()
               ? QStringLiteral("步骤 1/2：正在分析画面并生成修复提示词...")
               : QStringLiteral("步骤 1/2：%1").arg(statusText.trimmed()));
    const QString text = formatClusterStatusPrefix(rawText);
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->setBusyState(true, QStringLiteral("%1 (%2%)").arg(text).arg(mappedPct));
    }
    if (m_inspector) {
        m_inspector->setAiBusyState(true, mappedPct, text);
    }
}

void PaintingRestoreWorkspace::onAiPromptCompleted(const ai::AiRestorePromptResult& result)
{
    if (m_pendingHdJob.active) {
        onHdPromptCompleted(result);
        return;
    }
    if (!m_pendingAiJob.active) {
        return;
    }
    auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore));
    const bool promptOnly = m_pendingAiJob.promptOnly;

    if (result.cancelled) {
        onCancelAiRestore();
        return;
    }

    if (!result.ok || result.generatedPrompt.trimmed().isEmpty()) {
        const QString err = result.errorMessage.trimmed().isEmpty()
            ? QStringLiteral("生成修复提示词失败，请检查网络与 AI 配置后重试")
            : QStringLiteral("生成修复提示词失败：%1").arg(result.errorMessage.trimmed());
        onCancelAiRestore();
        if (aiTool) {
            aiTool->setStatusHint(err);
        }
        if (m_inspector) {
            m_inspector->setAiStatusMessage(err, true);
        }
        return;
    }

    const QString generatedPrompt = result.generatedPrompt.trimmed();
    appendDebugLogLine(
        m_pendingAiJob.debugDumpDir,
        QStringLiteral("[Cluster %1 Stage1 VL Prompt (%2)]\n%3\n")
            .arg(m_pendingAiJob.currentClusterIdx + 1U)
            .arg(result.modelName, generatedPrompt));

    // 单分块或仅生成提示词模式时，将 VL 提示词回显到面板文本框方便查看与微调
    if (promptOnly || m_pendingAiJob.clusters.size() <= 1U) {
        m_lastAutoGeneratedPrompt = generatedPrompt;
        m_lastAutoPromptBounds = m_pendingAiJob.activeCluster.clusterBoundsCanvas;
        if (aiTool) {
            aiTool->setCustomPrompt(generatedPrompt);
        }
    }

    if (promptOnly) {
        m_pendingAiJob = PendingAiJob{};
        if (aiTool) {
            aiTool->setBusyState(false);
        }
        if (m_inspector) {
            m_inspector->setAiBusyState(false);
            m_inspector->setAiStatusMessage(QStringLiteral("提示词已生成，可直接预览微调后点击「执行 AI 修复」"), false);
        }
        return;
    }

    const QString stage2Text = formatClusterStatusPrefix(
        QStringLiteral("步骤 2/2：修复提示词已生成，正在提交 %1 单图修复...").arg(m_pendingAiJob.modelName));
    const int stage2Pct = mapClusterProgressPercent(42);
    if (aiTool) {
        aiTool->setBusyState(true, QStringLiteral("%1 (%2%)").arg(stage2Text).arg(stage2Pct));
    }
    if (m_inspector) {
        m_inspector->setAiBusyState(true, stage2Pct, stage2Text);
    }
    dispatchAiRestoreStage2(generatedPrompt);
}

void PaintingRestoreWorkspace::onAiRestoreProgress(int percent, const QString& statusText)
{
    if (m_pendingHdJob.active) {
        onHdRestoreProgress(percent, statusText);
        return;
    }
    if (!m_pendingAiJob.active) {
        return;
    }
    const int clampedPct = std::clamp(percent, 0, 100);
    const int clusterPct = m_pendingAiJob.needVlPrompt
        ? (42 + (clampedPct * 48) / 100)
        : (8 + (clampedPct * 82) / 100);
    const int displayPct = mapClusterProgressPercent(clusterPct);
    const QString rawText = (m_pendingAiJob.needVlPrompt && !statusText.trimmed().isEmpty())
        ? QStringLiteral("步骤 2/2：%1").arg(statusText.trimmed())
        : statusText;
    const QString displayText = formatClusterStatusPrefix(rawText);
    if (auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore))) {
        aiTool->setBusyState(true, QStringLiteral("%1 (%2%)").arg(displayText).arg(displayPct));
    }
    if (m_inspector) {
        m_inspector->setAiBusyState(true, displayPct, displayText);
    }
}

void PaintingRestoreWorkspace::onAiRestoreCompleted(const ai::AiRestoreResult& result)
{
    if (m_pendingHdJob.active) {
        onHdRestoreCompleted(result);
        return;
    }
    if (!m_pendingAiJob.active) {
        return;
    }
    auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore));

    if (!result.ok) {
        const QString err = result.errorMessage.isEmpty()
            ? QStringLiteral("AI 修复请求失败")
            : result.errorMessage;
        onCancelAiRestore();
        if (aiTool) {
            aiTool->setStatusHint(err);
        }
        if (m_inspector) {
            m_inspector->setAiStatusMessage(err, true);
        }
        return;
    }

    if (!m_document || m_document->canvasSize() != m_pendingAiJob.canvasSize) {
        onCancelAiRestore();
        return;
    }

    const QString blendText = formatClusterStatusPrefix(QStringLiteral("正在后台执行亚像素配准与无缝融合..."));
    const int blendPct = mapClusterProgressPercent(92);
    if (aiTool) {
        aiTool->setBusyState(true, QStringLiteral("%1 (%2%)").arg(blendText).arg(blendPct));
    }
    if (m_inspector) {
        m_inspector->setAiBusyState(true, blendPct, blendText);
    }

    // 后台工作线程执行图像解码、宽高比安全重采样、亚像素配准与多重网格谐波融合，杜绝 3K 大图主线程卡顿
    const std::uint64_t jobToken = m_aiJobToken;
    auto cancelFlag = m_aiCancelFlag;
    QPointer<PaintingRestoreWorkspace> self(this);
    const QByteArray restoredBytes = result.restoredImagePng;
    AiClusterTask task = std::move(m_pendingAiJob.activeCluster);
    const float opacity01 = m_pendingAiJob.opacity01;
    const bool seamlessColorMatch = m_pendingAiJob.seamlessColorMatch;
    const QString debugDumpDir = m_pendingAiJob.debugDumpDir;
    const std::size_t clusterIdx = m_pendingAiJob.currentClusterIdx;

    m_aiWorkerBusy = true;
    std::thread([self, jobToken, cancelFlag, restoredBytes, task = std::move(task),
                 opacity01, seamlessColorMatch, debugDumpDir, clusterIdx]() mutable {
        struct PostResult {
            bool ok = false;
            QString errorMsg;
            doc::PrecomputedAiPatch patch;
        };
        PostResult post;

        auto cancelled = [&]() {
            return !cancelFlag || cancelFlag->load(std::memory_order_acquire);
        };

        if (!cancelled()) {
            QImage restoredImg = QImage::fromData(restoredBytes);
            if (restoredImg.isNull()) {
                post.errorMsg = QStringLiteral("无法解码 AI 返回的修复结果图像");
            } else {
                const QString pfx = (clusterIdx > 0U)
                    ? QStringLiteral("c%1_").arg(clusterIdx + 1U)
                    : QString();
                if (!debugDumpDir.isEmpty()) {
                    restoredImg.save(QDir(debugDumpDir).filePath(pfx + QStringLiteral("05_seedream_raw.png")), "PNG");
                }

                const QImage premul = alignReturnedAspectAndResize(restoredImg, task.roiCanvasRect.size());
                if (premul.isNull()) {
                    post.errorMsg = QStringLiteral("重采样 AI 修复结果图像失败");
                } else if (!cancelled()) {
                    if (!debugDumpDir.isEmpty()) {
                        premul.save(QDir(debugDumpDir).filePath(pfx + QStringLiteral("06_resized_to_roi.png")), "PNG");
                    }

                    const int roiW = task.roiCanvasRect.width();
                    const int roiH = task.roiCanvasRect.height();
                    const int roiStride = roiW * 4;
                    const std::size_t roiBytes = static_cast<std::size_t>(roiW) * static_cast<std::size_t>(roiH) * 4U;

                    std::vector<std::uint8_t> aiBuf(roiBytes, 0);
                    for (int y = 0; y < roiH; ++y) {
                        std::memcpy(
                            aiBuf.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(roiStride),
                            premul.constScanLine(y),
                            static_cast<std::size_t>(roiStride));
                    }

                    if (!cancelled()) {
                        algo::alignAiRestoredRoi(
                            task.origRoiRgba8Premul.data(),
                            aiBuf.data(),
                            task.maskAlpha8.data(),
                            roiW,
                            roiH,
                            aiBuf.data());
                    }

                    std::vector<std::uint8_t> dstOutBuf(roiBytes, 0);
                    const int effFeather = std::clamp(task.effectiveFeatherPx, 0, 32);
                    const bool changed = !cancelled() && algo::blendAiRestoredRoi(
                        task.origRoiRgba8Premul.data(),
                        task.dstBaseRgba8Premul.data(),
                        aiBuf.data(),
                        task.maskAlpha8.data(),
                        roiW,
                        roiH,
                        opacity01,
                        effFeather,
                        seamlessColorMatch,
                        dstOutBuf.data());

                    if (!changed) {
                        post.errorMsg = QStringLiteral("融合 AI 修复结果失败（未产生有效修改像素）");
                    } else if (!cancelled()) {
                        const QRect dirtyCanvas = task.clusterBoundsCanvas
                            .adjusted(-effFeather - 2, -effFeather - 2, effFeather + 2, effFeather + 2)
                            .intersected(task.roiCanvasRect);
                        if (dirtyCanvas.isEmpty()) {
                            post.errorMsg = QStringLiteral("融合区域边界为空");
                        } else {
                            const int dw = dirtyCanvas.width();
                            const int dh = dirtyCanvas.height();
                            const int dStride = dw * 4;
                            const int subX = dirtyCanvas.left() - task.roiCanvasRect.left();
                            const int subY = dirtyCanvas.top() - task.roiCanvasRect.top();
                            post.patch.dirtyCanvasRect = dirtyCanvas;
                            post.patch.strideBytes = dStride;
                            post.patch.pixelsRgba8Premul.resize(
                                static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh) * 4U);
                            for (int y = 0; y < dh; ++y) {
                                const std::uint8_t* srcRow = dstOutBuf.data()
                                    + (static_cast<std::size_t>(subY + y) * static_cast<std::size_t>(roiW)
                                       + static_cast<std::size_t>(subX)) * 4U;
                                std::memcpy(
                                    post.patch.pixelsRgba8Premul.data()
                                        + static_cast<std::size_t>(y) * static_cast<std::size_t>(dStride),
                                    srcRow,
                                    static_cast<std::size_t>(dStride));
                            }
                            post.ok = true;
                        }
                    }
                }
            }
        }

        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, jobToken, cancelFlag, post = std::move(post)]() mutable {
                if (!self) {
                    return;
                }
                if (jobToken != self->m_aiJobToken || !self->m_pendingAiJob.active
                    || !cancelFlag || cancelFlag->load(std::memory_order_acquire)) {
                    return;
                }
                self->m_aiWorkerBusy = false;
                auto* tool = dynamic_cast<editor::AiRestoreTool*>(
                    self->m_toolManager->tool(editor::ToolId::AiAutoRestore));

                if (!post.ok) {
                    const QString err = post.errorMsg.isEmpty()
                        ? QStringLiteral("后台融合 AI 修复结果失败")
                        : post.errorMsg;
                    self->onCancelAiRestore();
                    if (tool) tool->setStatusHint(err);
                    if (self->m_inspector) self->m_inspector->setAiStatusMessage(err, true);
                    return;
                }

                self->m_pendingAiJob.completedPatches.push_back(std::move(post.patch));
                ++self->m_pendingAiJob.currentClusterIdx;

                if (self->m_pendingAiJob.currentClusterIdx < self->m_pendingAiJob.clusters.size()) {
                    self->startCurrentAiClusterPrep();
                } else {
                    self->finishAiRestoreBatch();
                }
            },
            Qt::QueuedConnection);
    }).detach();
}

void PaintingRestoreWorkspace::finishAiRestoreBatch()
{
    const PendingAiJob job = std::move(m_pendingAiJob);
    m_pendingAiJob = PendingAiJob{};
    m_aiWorkerBusy = false;

    auto* aiTool = dynamic_cast<editor::AiRestoreTool*>(m_toolManager->tool(editor::ToolId::AiAutoRestore));
    if (aiTool) {
        aiTool->setBusyState(false);
    }
    if (m_inspector) {
        m_inspector->setAiBusyState(false);
    }

    if (!job.active || !m_document || m_document->canvasSize() != job.canvasSize || job.completedPatches.empty()) {
        return;
    }

    const QString layerTitle = (job.clusters.size() > 1U)
        ? QStringLiteral("AI 修复 (%1 · %2处分块)").arg(job.modelName).arg(job.clusters.size())
        : QStringLiteral("AI 修复 (%1)").arg(job.modelName);

    QUuid createdLayerId;
    const bool applied = m_document->applyPrecomputedAiPatches(
        job.completedPatches,
        job.outputToNewLayer,
        layerTitle,
        &createdLayerId);

    if (!applied) {
        const QString err = QStringLiteral("融合 AI 修复结果失败（目标图层可能已锁定）");
        if (aiTool) {
            aiTool->setStatusHint(err);
        }
        if (m_inspector) {
            m_inspector->setAiStatusMessage(err, true);
        }
        return;
    }

    if (!job.debugDumpDir.isEmpty()) {
        for (std::size_t i = 0; i < job.completedPatches.size(); ++i) {
            const QRect r = job.completedPatches[i].dirtyCanvasRect;
            const doc::CompositeBuffer afterComp = m_document->projection()->compositeSampleRegion(
                *m_document,
                doc::SampleScope::AllLayers,
                m_document->activeGroupId(),
                m_document->activeLayerId(),
                r);
            if (!afterComp.isEmpty()) {
                const QImage afterImg(
                    afterComp.pixels.data(),
                    afterComp.width(),
                    afterComp.height(),
                    afterComp.bytesPerLine(),
                    QImage::Format_RGBA8888_Premultiplied);
                const QString fname = (job.completedPatches.size() > 1U)
                    ? QStringLiteral("c%1_07_final_blended_roi.png").arg(i + 1U)
                    : QStringLiteral("07_final_blended_roi.png");
                afterImg.save(QDir(job.debugDumpDir).filePath(fname), "PNG");
            }
        }
    }

    // 绑定新建 AI 修复层，立即启用「按住对比原图 (\)」与「局部擦回原画」精修闭环
    if (job.outputToNewLayer && !createdLayerId.isNull()) {
        m_lastAiResultLayerId = createdLayerId;
        if (aiTool) {
            aiTool->setResultLayerId(createdLayerId);
        }
    }

    // 融合成功后暂存本次框选/涂抹并隐藏预览，既可立即查看完整效果，又支持一键「恢复上次」微调重试
    if (aiTool) {
        aiTool->stashMaskAndHide();
    }
    if (m_inspector) {
        const QString clusterNote = (job.clusters.size() > 1U)
            ? QStringLiteral("（共 %1 处连通域自动分块）").arg(job.clusters.size())
            : QString();
        m_inspector->setAiStatusMessage(
            job.outputToNewLayer
                ? QStringLiteral("AI 修复完成%1：已融合到新建顶层图层（按住 \\ 对比原图，可点「擦回原画」微调）").arg(clusterNote)
                : QStringLiteral("AI 修复完成%1：已无缝融合到当前图层（可点「恢复上次」微调重试）").arg(clusterNote),
            false);
    }
}

void PaintingRestoreWorkspace::syncAutoColorUi()
{
    if (!m_inspector) {
        return;
    }
    const bool hasImg = m_document && m_document->hasVisibleContent();
    const bool hasLut = m_autoColorActiveLut.isValid();
    m_inspector->setAutoColorOptions(m_autoColorOptions);
    m_inspector->setAutoColorHasImage(hasImg);
    m_inspector->setAutoColorPreviewEnabled(m_autoColorPreviewEnabled);
    m_inspector->setAutoColorStrength(m_autoColorStrength);
    m_inspector->setAutoColorHasActiveLut(hasLut);
}

void PaintingRestoreWorkspace::resetAutoColorState(bool clearStatus)
{
    m_autoColorBaseResult.reset();
    m_autoColorLastResult.reset();
    m_autoColorEditedPatches = {};
    m_autoColorActiveLut.clear();
    m_autoColorStrength = 100;
    m_autoColorPreviewEnabled = true;

    if (m_document) {
        m_document->clearAutoColorPreview();
    }
    if (auto* tool = dynamic_cast<editor::AutoColorTool*>(m_toolManager->tool(editor::ToolId::AutoColor))) {
        tool->setRoiMode(false);
        tool->clearQuad();
    }
    if (m_inspector) {
        m_inspector->setAutoColorResult(std::nullopt);
        if (clearStatus) {
            m_inspector->setAutoColorStatus(QString(), false);
        }
    }
    syncAutoColorUi();
}

void PaintingRestoreWorkspace::applyAutoColorResult(const algo::AutoColorCalibrationResult& result)
{
    m_autoColorLastResult = result;
    if (!result.success) {
        if (m_inspector) {
            m_inspector->setAutoColorResult(result);
        }
        syncAutoColorUi();
        return;
    }

    m_autoColorBaseResult = result;
    m_autoColorActiveLut = result.lut;
    for (std::size_t i = 0; i < 24; ++i) {
        m_autoColorEditedPatches[i] = result.patches[i].correctedRgb;
    }

    if (m_document) {
        m_document->setAutoColorPreview(
            m_autoColorActiveLut,
            static_cast<float>(m_autoColorStrength) / 100.0f,
            m_autoColorPreviewEnabled);
    }

    if (m_inspector) {
        m_inspector->setAutoColorResult(result);
    }
    syncAutoColorUi();
}

void PaintingRestoreWorkspace::onRunAutoColorFromReferenceImage()
{
    if (!m_document || !m_document->hasVisibleContent()) {
        if (m_inspector) {
            m_inspector->setAutoColorStatus(QStringLiteral("请先打开待校色的目标书画图像。"), true);
        }
        return;
    }

    const QString path = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("选择同光源 24 色卡参考图"),
        defaultDialogDirectory(),
        io::ImageCodecService::supportedOpenFilter());
    if (path.isEmpty()) {
        return;
    }
    m_lastDialogDir = QFileInfo(path).absolutePath();

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const io::ImageDeviceLoadResult loaded = io::ImageCodecService::loadImageToDevice(path);
    QApplication::restoreOverrideCursor();
    if (!loaded.ok || !loaded.device || !loaded.imageSize.isValid()) {
        if (m_inspector) {
            m_inspector->setAutoColorStatus(
                loaded.errorMessage.isEmpty() ? QStringLiteral("参考图解码失败。") : loaded.errorMessage,
                true);
        }
        return;
    }

    const QString fileName = QFileInfo(path).fileName();
    editor::ReferenceColorCardDialog dialog(
        fileName,
        loaded.imageSize,
        loaded.device,
        m_autoColorOptions,
        this);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    // 关闭弹窗后按用户确认的色卡标准与角点位置执行自动校色流程
    m_autoColorOptions = dialog.selectedOptions();

    QApplication::setOverrideCursor(Qt::WaitCursor);
    algo::AutoColorCalibrationResult result = dialog.executeCalibration();
    QApplication::restoreOverrideCursor();

    if (result.success) {
        result.detection.statusMessage =
            QStringLiteral("已从参考图「%1」提取 24 色卡校色模型并应用到当前画布。").arg(fileName);
    }
    applyAutoColorResult(result);
}

void PaintingRestoreWorkspace::onAutoColorPatchTweaked(int patchIndex, algo::Rgb8 newRgb, bool /*commit*/)
{
    if (patchIndex < 0 || patchIndex >= 24
        || !m_autoColorBaseResult.has_value() || !m_autoColorBaseResult->success) {
        return;
    }

    m_autoColorEditedPatches[static_cast<std::size_t>(patchIndex)] = newRgb;
    const algo::AutoColorCalibrationResult tweaked = algo::applyPatchTweaksToCalibrationResult(
        *m_autoColorBaseResult, m_autoColorEditedPatches, m_autoColorOptions.standard);
    m_autoColorLastResult = tweaked;
    m_autoColorActiveLut = tweaked.lut;

    if (m_document) {
        m_document->setAutoColorPreview(
            m_autoColorActiveLut,
            static_cast<float>(m_autoColorStrength) / 100.0f,
            m_autoColorPreviewEnabled);
    }

    if (m_inspector) {
        m_inspector->setAutoColorResult(tweaked);
    }
    syncAutoColorUi();
}

void PaintingRestoreWorkspace::onAutoColorResetPatch(int patchIndex)
{
    if (patchIndex < 0 || patchIndex >= 24
        || !m_autoColorBaseResult.has_value() || !m_autoColorBaseResult->success) {
        return;
    }
    const algo::Rgb8 baseRgb = m_autoColorBaseResult->patches[static_cast<std::size_t>(patchIndex)].correctedRgb;
    onAutoColorPatchTweaked(patchIndex, baseRgb, true);
}

void PaintingRestoreWorkspace::onBakeAutoColorToActiveLayer()
{
    if (!m_document || !m_autoColorActiveLut.isValid()) {
        return;
    }
    if (!m_document->canPaintOnActiveLayer()) {
        if (m_inspector) {
            m_inspector->setAutoColorStatus(QStringLiteral("当前选中的图层已锁定或不是可编辑像素图层，无法合并应用。"), true);
        }
        return;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool baked = m_document->bakeAutoColorToActiveLayer(
        m_autoColorActiveLut,
        static_cast<float>(m_autoColorStrength) / 100.0f,
        QStringLiteral("自动校色 (24色卡)"));
    QApplication::restoreOverrideCursor();

    if (!baked) {
        if (m_inspector) {
            m_inspector->setAutoColorStatus(QStringLiteral("合并应用到图层失败（当前图层可能为空或校色强度为 0）。"), true);
        }
        return;
    }

    resetAutoColorState(false);
    if (m_inspector) {
        m_inspector->setAutoColorStatus(QStringLiteral("已将 24 色卡自动校色结果合并到当前图层（支持 Ctrl+Z 一步撤销）。"), false);
    }
}

void PaintingRestoreWorkspace::onClearAutoColor()
{
    resetAutoColorState(false);
    if (m_inspector) {
        m_inspector->setAutoColorStatus(QStringLiteral("已清除自动校色结果。"), false);
    }
}

void PaintingRestoreWorkspace::syncColorGradingUi(const QString& preferredSelectId)
{
    if (!m_inspector || !m_document) {
        return;
    }
    m_inspector->setColorGradingHasImage(m_document->hasVisibleContent());
    m_inspector->setColorGradingStack(m_document->colorGradingStack(), preferredSelectId);
}

void PaintingRestoreWorkspace::refreshColorGradingHistogramIfActive()
{
    if (!m_colorGradingHistogramDirty || !m_document || !m_inspector || !m_toolManager) {
        return;
    }
    if (m_toolManager->activeToolId() != editor::ToolId::ManualColor) {
        return;
    }
    m_colorGradingHistogramDirty = false;
    m_inspector->setColorGradingHistogram(m_document->computeDocumentLuminanceHistogram());
}

void PaintingRestoreWorkspace::onBakeColorGradingToActiveLayer()
{
    if (!m_document) {
        return;
    }
    if (!m_document->canPaintOnActiveLayer()) {
        QMessageBox::information(
            this,
            QStringLiteral("调色"),
            QStringLiteral("当前选中的图层已锁定或不是可编辑像素图层，无法合并应用。"));
        return;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool baked = m_document->bakeColorGradingToActiveLayer(QStringLiteral("调色"));
    QApplication::restoreOverrideCursor();

    if (!baked) {
        QMessageBox::information(
            this,
            QStringLiteral("调色"),
            QStringLiteral("当前没有有效的非破坏性调色参数可应用到图层。"));
        return;
    }

    m_colorGradingHistogramDirty = true;
    syncColorGradingUi();
    refreshColorGradingHistogramIfActive();
}

bool PaintingRestoreWorkspace::executeLayerExtraction(
    const algo::LayerExtractionParams& params,
    QString* errorOut)
{
    if (!m_document) {
        return false;
    }

    const bool activeOnly = (params.source == algo::LayerExtractionSource::ActiveLayerOnly);
    if (activeOnly) {
        auto active = m_document->activeLayer();
        if (!active || active->type() != doc::LayerType::Raster || !active->hasVisualContent()) {
            const QString msg = QStringLiteral("当前活动图层为空或非像素图层，请先选中含图像内容的图层或切换为「合并可见图层」。");
            m_inspector->setLayerExtractStatus(msg, true);
            if (errorOut) {
                *errorOut = msg;
            }
            return false;
        }
    } else if (!m_document->hasVisibleContent()) {
        const QString msg = QStringLiteral("当前画布无可见图像内容，无法执行分层提取。");
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    QElapsedTimer timer;
    timer.start();

    const QSize canvasSize = m_document->canvasSize();
    auto srcDevice = m_document->projection()->compositeFullToDevice(
        *m_document,
        activeOnly,
        params.applyPostEffects);
    if (!srcDevice || srcDevice->allocatedTileCount() == 0) {
        const QString msg = QStringLiteral("提取源区域无有效像素。");
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    m_inspector->setLayerExtractBusy(true);
    const QString layerTitle = algo::layerExtractionLayerName(params.kind);

    algo::LayerExtractionResult extractRes;
    std::shared_ptr<doc::RasterLayer> builtLayer;
    std::atomic<bool> cancelFlag{false};

    const bool ok = runProjectIoOnWorker(
        this,
        QStringLiteral("分层提取"),
        QStringLiteral("正在提取「%1」...").arg(layerTitle),
        [&](const io::ProjectProgressFn& progressFn) {
            extractRes = algo::extractLayerFromPaintDevice(
                *srcDevice,
                canvasSize,
                params,
                progressFn,
                &cancelFlag);
            if (!extractRes.ok || extractRes.cancelled || extractRes.empty || !extractRes.extractedDevice) {
                return extractRes.ok && !extractRes.cancelled;
            }
            if (progressFn) {
                progressFn(96, QStringLiteral("正在构建「%1」图层金字塔...").arg(extractRes.suggestedLayerName));
            }
            builtLayer = std::make_shared<doc::RasterLayer>(
                extractRes.suggestedLayerName,
                extractRes.extractedDevice,
                canvasSize);
            return true;
        },
        &cancelFlag);

    m_inspector->setLayerExtractBusy(false);

    if (extractRes.cancelled || cancelFlag.load(std::memory_order_acquire)) {
        const QString msg = QStringLiteral("已取消「%1」。").arg(layerTitle);
        m_inspector->setLayerExtractStatus(msg, false);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }
    if (!ok) {
        const QString msg = extractRes.errorMessage.isEmpty()
            ? QStringLiteral("「%1」执行失败。").arg(layerTitle)
            : extractRes.errorMessage;
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }
    if (extractRes.empty || !builtLayer) {
        const QString msg = QStringLiteral("未检测到「%1」对应特征像素，可调高灵敏度后重试。").arg(layerTitle);
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    m_document->addExtractedRasterLayers(
        {std::move(builtLayer)},
        QStringLiteral("分层提取 - %1").arg(extractRes.suggestedLayerName));

    m_inspector->setLayerExtractStatus(
        QStringLiteral("已新建图层「%1」（像素占比 %2%，耗时 %3 ms）")
            .arg(extractRes.suggestedLayerName)
            .arg(extractRes.coveragePercent, 0, 'f', 1)
            .arg(timer.elapsed()),
        false);
    return true;
}

bool PaintingRestoreWorkspace::executeBatchColorExtraction(
    const algo::LayerExtractionParams& baseParams,
    QString* errorOut)
{
    if (!m_document) {
        return false;
    }

    const bool activeOnly = (baseParams.source == algo::LayerExtractionSource::ActiveLayerOnly);
    if (activeOnly) {
        auto active = m_document->activeLayer();
        if (!active || active->type() != doc::LayerType::Raster || !active->hasVisualContent()) {
            const QString msg = QStringLiteral("当前活动图层为空或非像素图层，无法执行全部分色提取。");
            m_inspector->setLayerExtractStatus(msg, true);
            if (errorOut) {
                *errorOut = msg;
            }
            return false;
        }
    } else if (!m_document->hasVisibleContent()) {
        const QString msg = QStringLiteral("当前画布无可见图像内容，无法执行全部分色提取。");
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    static constexpr algo::LayerExtractionKind kColorKinds[] = {
        algo::LayerExtractionKind::Red,
        algo::LayerExtractionKind::Orange,
        algo::LayerExtractionKind::Yellow,
        algo::LayerExtractionKind::Green,
        algo::LayerExtractionKind::Cyan,
        algo::LayerExtractionKind::Blue,
        algo::LayerExtractionKind::Purple,
        algo::LayerExtractionKind::White,
    };

    QElapsedTimer timer;
    timer.start();

    const QSize canvasSize = m_document->canvasSize();
    auto srcDevice = m_document->projection()->compositeFullToDevice(
        *m_document,
        activeOnly,
        baseParams.applyPostEffects);
    if (!srcDevice || srcDevice->allocatedTileCount() == 0) {
        const QString msg = QStringLiteral("提取源区域无有效像素。");
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    m_inspector->setLayerExtractBusy(true);
    std::vector<std::shared_ptr<doc::RasterLayer>> builtLayers;
    std::atomic<bool> cancelFlag{false};
    QString errMsg;

    const bool ok = runProjectIoOnWorker(
        this,
        QStringLiteral("一键全部分色提取"),
        QStringLiteral("正在依次提取 8 个色彩图层..."),
        [&](const io::ProjectProgressFn& progressFn) {
            constexpr int kCount = static_cast<int>(std::size(kColorKinds));
            for (int idx = 0; idx < kCount; ++idx) {
                if (cancelFlag.load(std::memory_order_acquire)) {
                    return false;
                }
                algo::LayerExtractionParams p = baseParams;
                p.kind = kColorKinds[idx];
                const QString name = algo::layerExtractionLayerName(p.kind);
                auto subProgress = [&](int subPct, const QString&) {
                    if (progressFn) {
                        const int totalPct = (idx * 100 + subPct) / kCount;
                        progressFn(
                            std::clamp(totalPct, 0, 99),
                            QStringLiteral("正在提取「%1」 (%2/%3)...").arg(name).arg(idx + 1).arg(kCount));
                    }
                };
                const algo::LayerExtractionResult r = algo::extractLayerFromPaintDevice(
                    *srcDevice,
                    canvasSize,
                    p,
                    subProgress,
                    &cancelFlag);
                if (r.cancelled) {
                    return false;
                }
                if (!r.ok) {
                    errMsg = r.errorMessage;
                    return false;
                }
                if (!r.empty && r.extractedDevice) {
                    builtLayers.push_back(std::make_shared<doc::RasterLayer>(
                        r.suggestedLayerName,
                        r.extractedDevice,
                        canvasSize));
                }
            }
            if (progressFn) {
                progressFn(100, QStringLiteral("全部分色提取完成"));
            }
            return true;
        },
        &cancelFlag);

    m_inspector->setLayerExtractBusy(false);

    if (cancelFlag.load(std::memory_order_acquire)) {
        const QString msg = QStringLiteral("已取消一键全部分色提取。");
        m_inspector->setLayerExtractStatus(msg, false);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }
    if (!ok) {
        const QString msg = errMsg.isEmpty() ? QStringLiteral("一键全部分色提取失败。") : errMsg;
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }
    if (builtLayers.empty()) {
        const QString msg = QStringLiteral("未提取到有效色彩图层，可调高灵敏度后重试。");
        m_inspector->setLayerExtractStatus(msg, true);
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    }

    const int createdCount = static_cast<int>(builtLayers.size());
    m_document->addExtractedRasterLayers(std::move(builtLayers), QStringLiteral("分层提取 - 全部色彩层"));
    m_inspector->setLayerExtractStatus(
        QStringLiteral("已在当前组内新建 %1 个色彩提取层（耗时 %2 ms）").arg(createdCount).arg(timer.elapsed()),
        false);
    return true;
}

void PaintingRestoreWorkspace::syncAiMattingModelStatus()
{
    if (!m_inspector) {
        return;
    }
    QString missing;
    const bool ready = algo::matting::isInteractiveMattingModelReady(&missing);
    m_inspector->setAiMattingModelStatus(ready, ready ? QString() : missing);
}

void PaintingRestoreWorkspace::resetAiMattingSession(bool clearTool)
{
    onCancelAiMatting();
    m_mattingCache = {};
    m_mattingPendingPromptRerun = false;
    m_mattingPendingRefineRerun = false;
    if (clearTool) {
        if (auto* mattingTool = dynamic_cast<editor::AiMattingTool*>(m_toolManager->tool(editor::ToolId::AiMatting))) {
            mattingTool->clearSession();
        }
    }
    if (m_inspector) {
        m_inspector->setAiMattingStatusMessage(QString(), false);
    }
}

void PaintingRestoreWorkspace::onCancelAiMatting()
{
    ++m_mattingJobToken;
    if (m_mattingCancelFlag) {
        m_mattingCancelFlag->store(true, std::memory_order_release);
        m_mattingCancelFlag.reset();
    }
    m_mattingPendingPromptRerun = false;
    m_mattingPendingRefineRerun = false;
    if (m_mattingBusy) {
        m_mattingBusy = false;
        if (auto* mattingTool = dynamic_cast<editor::AiMattingTool*>(m_toolManager->tool(editor::ToolId::AiMatting))) {
            mattingTool->setBusyState(false);
        }
        if (m_inspector) {
            m_inspector->setAiMattingBusyState(false);
            m_inspector->setAiMattingStatusMessage(QStringLiteral("已取消 AI 抠图计算。"), false);
        }
    }
}

void PaintingRestoreWorkspace::onAiMattingPromptsChanged()
{
    auto* mattingTool = dynamic_cast<editor::AiMattingTool*>(m_toolManager->tool(editor::ToolId::AiMatting));
    if (!mattingTool || !m_document || !m_document->hasVisibleContent()) {
        return;
    }

    if (!mattingTool->hasPrompts()) {
        m_mattingCache.lastAiProb01.clear();
        if (m_inspector) {
            m_inspector->setAiMattingStatusMessage(QString(), false);
        }
        return;
    }

    if (m_mattingBusy) {
        // 正在执行上一轮推理时合并请求，完成后立即重算最新点/框，杜绝后台线程堆积
        m_mattingPendingPromptRerun = true;
        return;
    }

    QString missingReason;
    if (!algo::matting::isInteractiveMattingModelReady(&missingReason)) {
        if (m_inspector) {
            m_inspector->setAiMattingModelStatus(false, missingReason);
            m_inspector->setAiMattingStatusMessage(missingReason, true);
        }
        return;
    }

    const QSize canvasSize = m_document->canvasSize();
    const std::uint64_t docRev = m_document->visualRevision();
    const algo::MattingPromptSet prompts = mattingTool->prompts();
    const algo::MattingRefineParams refineParams = mattingTool->refineParams();

    const QRect existingRoi = (m_mattingCache.encodedRoi
                               && m_mattingCache.sourceVisualRevision == docRev
                               && m_mattingCache.sourceCanvasSize == canvasSize)
        ? m_mattingCache.encodedRoi->roiCanvasRect
        : QRect();
    const QRect targetRoi = editor::AiMattingTool::computeAdaptiveFocusRoi(prompts, canvasSize, existingRoi);
    if (!targetRoi.isValid() || targetRoi.isEmpty()) {
        return;
    }

    const bool reuseEncoded = m_mattingCache.encodedRoi
        && m_mattingCache.encodedRoi->isValid()
        && m_mattingCache.sourceVisualRevision == docRev
        && m_mattingCache.sourceCanvasSize == canvasSize
        && m_mattingCache.encodedRoi->roiCanvasRect == targetRoi;

    std::shared_ptr<const algo::MattingEncodedRoi> cachedEncoded = reuseEncoded ? m_mattingCache.encodedRoi : nullptr;
    std::vector<std::uint8_t> capturedRgb8;
    std::vector<std::uint8_t> capturedAlpha8;
    QSize capturedWorkingSize;

    if (!reuseEncoded) {
        // 主线程仅通过 Mipmap 按需合成目标 ROI 的 <= 1280px 工作图（1GB TIF 毫秒级、零整图分配）
        constexpr int kMaxWorkingEdge = 1280;
        const int longestRoi = std::max(targetRoi.width(), targetRoi.height());
        const double targetScale = (longestRoi > kMaxWorkingEdge)
            ? (static_cast<double>(kMaxWorkingEdge) / static_cast<double>(longestRoi))
            : 1.0;
        const doc::CompositeBuffer comp = m_document->projection()->compositeViewportRegion(
            *m_document, targetScale, targetRoi);
        if (comp.isEmpty()) {
            if (m_inspector) {
                m_inspector->setAiMattingStatusMessage(QStringLiteral("当前区域无可分析像素。"), true);
            }
            return;
        }

        // 若合成层尺寸仍超出上限，按工作分辨率规整，并解预乘平铺浅灰底
        int workW = comp.width();
        int workH = comp.height();
        std::vector<std::uint8_t> workPremul;
        const std::uint8_t* premulSrc = comp.pixels.data();
        if (std::max(workW, workH) > kMaxWorkingEdge) {
            const double sc = static_cast<double>(kMaxWorkingEdge) / static_cast<double>(std::max(workW, workH));
            const int dstW = std::max(1, static_cast<int>(std::lround(workW * sc)));
            const int dstH = std::max(1, static_cast<int>(std::lround(workH * sc)));
            workPremul.resize(static_cast<std::size_t>(dstW) * dstH * 4U);
            if (algo::resizeRgba8Premul(
                    comp.pixels.data(),
                    workW,
                    workH,
                    comp.bytesPerLine(),
                    dstW,
                    dstH,
                    workPremul.data(),
                    dstW * 4)) {
                workW = dstW;
                workH = dstH;
                premulSrc = workPremul.data();
            }
        }

        capturedWorkingSize = QSize(workW, workH);
        const std::size_t pixCount = static_cast<std::size_t>(workW) * workH;
        capturedRgb8.resize(pixCount * 3U);
        capturedAlpha8.resize(pixCount);
        constexpr int kBgGray = 240;
        for (std::size_t i = 0; i < pixCount; ++i) {
            const std::uint8_t r = premulSrc[i * 4 + 0];
            const std::uint8_t g = premulSrc[i * 4 + 1];
            const std::uint8_t b = premulSrc[i * 4 + 2];
            const std::uint8_t a = premulSrc[i * 4 + 3];
            capturedAlpha8[i] = a;
            if (a == 255) {
                capturedRgb8[i * 3 + 0] = r;
                capturedRgb8[i * 3 + 1] = g;
                capturedRgb8[i * 3 + 2] = b;
            } else if (a == 0) {
                capturedRgb8[i * 3 + 0] = kBgGray;
                capturedRgb8[i * 3 + 1] = kBgGray;
                capturedRgb8[i * 3 + 2] = kBgGray;
            } else {
                const int invA = 255 - static_cast<int>(a);
                capturedRgb8[i * 3 + 0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(r) + (kBgGray * invA + 127) / 255, 0, 255));
                capturedRgb8[i * 3 + 1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(g) + (kBgGray * invA + 127) / 255, 0, 255));
                capturedRgb8[i * 3 + 2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(b) + (kBgGray * invA + 127) / 255, 0, 255));
            }
        }
    }

    const bool preserveManual = reuseEncoded && mattingTool->hasManualBrushEdits();
    std::vector<std::uint8_t> manualOverrideCopy;
    if (preserveManual) {
        manualOverrideCopy = mattingTool->manualOverride8();
    }

    const std::uint64_t token = ++m_mattingJobToken;
    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    m_mattingCancelFlag = cancelFlag;
    m_mattingBusy = true;
    m_mattingPendingPromptRerun = false;

    const QString busyMsg = reuseEncoded
        ? QStringLiteral("正在实时解码提示点并精修边缘...")
        : QStringLiteral("正在编码当前目标区域特征（首次约 0.5–1.5 秒，后续点击毫秒级响应）...");
    mattingTool->setBusyState(true, busyMsg);
    if (m_inspector) {
        m_inspector->setAiMattingBusyState(true, reuseEncoded ? 55 : 22, busyMsg);
    }

    QPointer<PaintingRestoreWorkspace> weakSelf(this);
    std::thread([weakSelf,
                 token,
                 cancelFlag,
                 docRev,
                 canvasSize,
                 targetRoi,
                 prompts,
                 refineParams,
                 cachedEncoded = std::move(cachedEncoded),
                 capturedRgb8 = std::move(capturedRgb8),
                 capturedAlpha8 = std::move(capturedAlpha8),
                 capturedWorkingSize,
                 preserveManual,
                 manualOverrideCopy = std::move(manualOverrideCopy)]() mutable {
        QElapsedTimer timer;
        timer.start();

        bool ok = true;
        QString errMsg;
        std::shared_ptr<const algo::MattingEncodedRoi> activeEncoded = std::move(cachedEncoded);
        const bool didEncode = !activeEncoded;

        if (!activeEncoded) {
            auto fresh = std::make_shared<algo::MattingEncodedRoi>();
            ok = algo::matting::encodeInteractiveMattingRoi(
                capturedRgb8.data(),
                capturedAlpha8.data(),
                capturedWorkingSize.width(),
                capturedWorkingSize.height(),
                targetRoi,
                *fresh,
                &errMsg);
            if (ok) {
                activeEncoded = std::move(fresh);
            }
        }

        if (cancelFlag->load(std::memory_order_acquire)) {
            return;
        }

        std::vector<float> prob01;
        float score = 0.0f;
        int chosenVariant = 0;
        if (ok) {
            ok = algo::matting::decodeInteractiveMattingPrompts(
                *activeEncoded,
                prompts,
                refineParams.maskVariant,
                prob01,
                &score,
                &chosenVariant,
                &errMsg);
        }

        if (cancelFlag->load(std::memory_order_acquire)) {
            return;
        }

        std::vector<std::uint8_t> refinedAlpha8;
        if (ok) {
            const std::vector<std::uint8_t>* ovPtr =
                (preserveManual && manualOverrideCopy.size() == prob01.size())
                    ? &manualOverrideCopy
                    : nullptr;
            ok = algo::matting::refineMattingAlphaWorking(
                activeEncoded->workingRgb8,
                activeEncoded->workingAlpha8,
                activeEncoded->workingSize.width(),
                activeEncoded->workingSize.height(),
                prob01,
                ovPtr,
                refineParams,
                refinedAlpha8);
            if (!ok && errMsg.isEmpty()) {
                errMsg = QStringLiteral("边缘引导精修失败。");
            }
        }

        if (cancelFlag->load(std::memory_order_acquire)) {
            return;
        }

        const qint64 elapsedMs = timer.elapsed();
        QMetaObject::invokeMethod(
            qApp,
            [weakSelf,
             token,
             ok,
             errMsg,
             docRev,
             canvasSize,
             didEncode,
             score,
             chosenVariant,
             elapsedMs,
             preserveManual,
             activeEncoded = std::move(activeEncoded),
             prob01 = std::move(prob01),
             refinedAlpha8 = std::move(refinedAlpha8)]() mutable {
                if (!weakSelf || token != weakSelf->m_mattingJobToken) {
                    return;
                }
                weakSelf->m_mattingBusy = false;
                weakSelf->m_mattingCancelFlag.reset();

                auto* tool = dynamic_cast<editor::AiMattingTool*>(
                    weakSelf->m_toolManager->tool(editor::ToolId::AiMatting));
                if (tool) {
                    tool->setBusyState(false);
                }

                if (ok && activeEncoded) {
                    weakSelf->m_mattingCache.sourceVisualRevision = docRev;
                    weakSelf->m_mattingCache.sourceCanvasSize = canvasSize;
                    weakSelf->m_mattingCache.encodedRoi = activeEncoded;
                    weakSelf->m_mattingCache.lastAiProb01 = std::move(prob01);
                    if (tool) {
                        tool->setPreviewData(
                            activeEncoded->roiCanvasRect,
                            activeEncoded->workingSize,
                            activeEncoded->workingRgb8,
                            refinedAlpha8,
                            preserveManual);
                    }
                    if (weakSelf->m_inspector) {
                        weakSelf->m_inspector->setAiMattingBusyState(false);
                        weakSelf->m_inspector->setAiMattingStatusMessage(
                            QStringLiteral("%1完成（层 %2，置信度 %3%，耗时 %4 ms）— 按 Enter 应用")
                                .arg(didEncode ? QStringLiteral("编码并抠图") : QStringLiteral("实时微调"))
                                .arg(chosenVariant)
                                .arg(std::clamp(static_cast<int>(std::lround(score * 100.0f)), 0, 100))
                                .arg(elapsedMs),
                            false);
                    }
                } else {
                    if (weakSelf->m_inspector) {
                        weakSelf->m_inspector->setAiMattingBusyState(false);
                        weakSelf->m_inspector->setAiMattingStatusMessage(
                            errMsg.isEmpty() ? QStringLiteral("AI 智能抠图推理失败。") : errMsg,
                            true);
                    }
                }

                if (weakSelf->m_mattingPendingPromptRerun) {
                    weakSelf->m_mattingPendingPromptRerun = false;
                    weakSelf->onAiMattingPromptsChanged();
                } else if (weakSelf->m_mattingPendingRefineRerun) {
                    weakSelf->m_mattingPendingRefineRerun = false;
                    weakSelf->onAiMattingRefineChanged();
                }
            },
            Qt::QueuedConnection);
    }).detach();
}

void PaintingRestoreWorkspace::onAiMattingRefineChanged()
{
    auto* mattingTool = dynamic_cast<editor::AiMattingTool*>(m_toolManager->tool(editor::ToolId::AiMatting));
    if (!mattingTool || !m_mattingCache.encodedRoi || !m_mattingCache.encodedRoi->isValid()
        || m_mattingCache.lastAiProb01.empty()) {
        return;
    }
    if (m_mattingBusy) {
        m_mattingPendingRefineRerun = true;
        return;
    }

    const auto& enc = *m_mattingCache.encodedRoi;
    const auto params = mattingTool->refineParams();
    const std::vector<std::uint8_t>* ovPtr =
        (mattingTool->hasManualBrushEdits() && mattingTool->manualOverride8().size() == m_mattingCache.lastAiProb01.size())
            ? &mattingTool->manualOverride8()
            : nullptr;

    std::vector<std::uint8_t> refinedAlpha8;
    if (algo::matting::refineMattingAlphaWorking(
            enc.workingRgb8,
            enc.workingAlpha8,
            enc.workingSize.width(),
            enc.workingSize.height(),
            m_mattingCache.lastAiProb01,
            ovPtr,
            params,
            refinedAlpha8)) {
        mattingTool->updateRefinedAlphaOnly(refinedAlpha8);
    }
}

void PaintingRestoreWorkspace::onApplyAiMatting()
{
    auto* mattingTool = dynamic_cast<editor::AiMattingTool*>(m_toolManager->tool(editor::ToolId::AiMatting));
    if (!mattingTool || !m_document || m_mattingBusy) {
        return;
    }
    if (!mattingTool->hasPreviewMatte() || !m_mattingCache.encodedRoi || m_mattingCache.lastAiProb01.empty()) {
        if (m_inspector) {
            m_inspector->setAiMattingStatusMessage(QStringLiteral("请先框选或点选目标并生成预览后再应用。"), true);
        }
        return;
    }

    const algo::MattingOutputMode outMode = mattingTool->outputMode();
    const bool activeOnly = (outMode == algo::MattingOutputMode::CutToNewLayer
                             || outMode == algo::MattingOutputMode::EraseBackground);
    if (activeOnly && !m_document->canPaintOnActiveLayer()) {
        if (m_inspector) {
            m_inspector->setAiMattingStatusMessage(
                QStringLiteral("当前活动图层已锁定或非像素图层，无法执行剪切或删除背景；请解锁或改选「抠出到新建图层」。"),
                true);
        }
        return;
    }

    const QSize canvasSize = m_document->canvasSize();
    const auto srcDevice = m_document->projection()->compositeFullToDevice(*m_document, activeOnly, true);
    if (!srcDevice || srcDevice->allocatedTileCount() == 0) {
        if (m_inspector) {
            m_inspector->setAiMattingStatusMessage(QStringLiteral("当前源图层无有效像素。"), true);
        }
        return;
    }

    const QRect roiCanvas = m_mattingCache.encodedRoi->roiCanvasRect;
    const QSize workingSize = m_mattingCache.encodedRoi->workingSize;
    const std::vector<float> aiProbCopy = m_mattingCache.lastAiProb01;
    std::vector<std::uint8_t> manualOverrideCopy;
    if (mattingTool->hasManualBrushEdits() && mattingTool->manualOverride8().size() == aiProbCopy.size()) {
        manualOverrideCopy = mattingTool->manualOverride8();
    }
    const algo::MattingRefineParams refineParams = mattingTool->refineParams();
    const bool needForegroundRgba = (outMode == algo::MattingOutputMode::NewLayer
                                     || outMode == algo::MattingOutputMode::CutToNewLayer);

    const std::uint64_t token = ++m_mattingJobToken;
    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    m_mattingCancelFlag = cancelFlag;
    m_mattingBusy = true;

    mattingTool->setBusyState(true, QStringLiteral("正在原分辨率精抠并生成结果..."));
    if (m_inspector) {
        m_inspector->setAiMattingBusyState(true, 15, QStringLiteral("正在原分辨率精抠并生成结果..."));
    }

    QPointer<PaintingRestoreWorkspace> weakSelf(this);
    std::thread([weakSelf,
                 token,
                 cancelFlag,
                 srcDevice,
                 canvasSize,
                 roiCanvas,
                 workingSize,
                 aiProbCopy = std::move(aiProbCopy),
                 manualOverrideCopy = std::move(manualOverrideCopy),
                 refineParams,
                 outMode,
                 needForegroundRgba]() mutable {
        QElapsedTimer timer;
        timer.start();

        auto progressCb = [weakSelf, token](int pct, const QString& stage) {
            QMetaObject::invokeMethod(
                qApp,
                [weakSelf, token, pct, stage]() {
                    if (!weakSelf || token != weakSelf->m_mattingJobToken || !weakSelf->m_mattingBusy) {
                        return;
                    }
                    if (weakSelf->m_inspector) {
                        weakSelf->m_inspector->setAiMattingBusyState(true, pct, stage);
                    }
                },
                Qt::QueuedConnection);
        };

        const std::vector<std::uint8_t>* ovPtr = manualOverrideCopy.empty() ? nullptr : &manualOverrideCopy;
        algo::matting::MattingFullResOutput fullRes = algo::matting::buildFullResMattingOutput(
            *srcDevice,
            canvasSize,
            roiCanvas,
            workingSize,
            aiProbCopy,
            ovPtr,
            refineParams,
            needForegroundRgba,
            progressCb,
            cancelFlag.get());

        if (cancelFlag->load(std::memory_order_acquire)) {
            return;
        }

        const qint64 elapsedMs = timer.elapsed();
        QMetaObject::invokeMethod(
            qApp,
            [weakSelf, token, outMode, elapsedMs, fullRes = std::move(fullRes)]() mutable {
                if (!weakSelf || token != weakSelf->m_mattingJobToken) {
                    return;
                }
                weakSelf->m_mattingBusy = false;
                weakSelf->m_mattingCancelFlag.reset();

                auto* tool = dynamic_cast<editor::AiMattingTool*>(
                    weakSelf->m_toolManager->tool(editor::ToolId::AiMatting));
                if (tool) {
                    tool->setBusyState(false);
                }
                if (weakSelf->m_inspector) {
                    weakSelf->m_inspector->setAiMattingBusyState(false);
                }

                if (!fullRes.ok || fullRes.cancelled) {
                    if (weakSelf->m_inspector) {
                        weakSelf->m_inspector->setAiMattingStatusMessage(
                            fullRes.errorMessage.isEmpty() ? QStringLiteral("原分辨率抠图生成失败。") : fullRes.errorMessage,
                            true);
                    }
                    return;
                }
                if (fullRes.empty) {
                    if (weakSelf->m_inspector) {
                        weakSelf->m_inspector->setAiMattingStatusMessage(
                            QStringLiteral("当前抠图前景为空，请添加绿色保留点 (+) 后重试。"),
                            true);
                    }
                    return;
                }

                QUuid createdLayerId;
                const bool applied = weakSelf->m_document->applyMattingResult(
                    outMode,
                    std::move(fullRes.alphaMaskDevice),
                    fullRes.tightBoundsCanvas,
                    std::move(fullRes.foregroundRgbaDevice),
                    QStringLiteral("智能抠图"),
                    &createdLayerId);

                if (!applied) {
                    if (weakSelf->m_inspector) {
                        weakSelf->m_inspector->setAiMattingStatusMessage(
                            QStringLiteral("应用抠图结果失败，请检查当前图层是否可编辑。"),
                            true);
                    }
                    return;
                }

                // 清理本次交互覆盖层与缓存，让新生成的透明图层或蚂蚁线选区立刻清晰可见
                weakSelf->m_mattingCache = {};
                if (tool) {
                    tool->clearSession();
                }

                QString summary;
                switch (outMode) {
                case algo::MattingOutputMode::NewLayer:
                    summary = QStringLiteral("已抠出到新建透明图层「智能抠图」（耗时 %1 ms），支持 Ctrl+Z 撤销。").arg(elapsedMs);
                    break;
                case algo::MattingOutputMode::Selection:
                    summary = QStringLiteral("已将精细抠图蒙版转为活动选区（耗时 %1 ms），可直接调色、变换或自动修复。").arg(elapsedMs);
                    break;
                case algo::MattingOutputMode::CutToNewLayer:
                    summary = QStringLiteral("已剪切前景至新建图层「智能抠图」（耗时 %1 ms），支持 Ctrl+Z 撤销。").arg(elapsedMs);
                    break;
                case algo::MattingOutputMode::EraseBackground:
                    summary = QStringLiteral("已删除当前图层背景并保留抠出前景（耗时 %1 ms），支持 Ctrl+Z 撤销。").arg(elapsedMs);
                    break;
                }
                if (weakSelf->m_inspector) {
                    weakSelf->m_inspector->setAiMattingStatusMessage(summary, false);
                }
            },
            Qt::QueuedConnection);
    }).detach();
}

bool PaintingRestoreWorkspace::isHdRestorePipelineBusy() const
{
    return m_pendingHdJob.active || m_hdWorkerBusy;
}

void PaintingRestoreWorkspace::onHdCompareOriginalChanged(bool active)
{
    if (!m_document) {
        return;
    }
    if (active) {
        if (!m_lastHdResultLayerId.isNull() && !m_hdCompareHidLayer) {
            if (auto node = m_document->findNode(m_lastHdResultLayerId); node && node->isVisible()) {
                m_document->previewNodeVisible(m_lastHdResultLayerId, false);
                m_hdCompareHidLayer = true;
            }
        }
    } else if (m_hdCompareHidLayer) {
        if (!m_lastHdResultLayerId.isNull()) {
            m_document->previewNodeVisible(m_lastHdResultLayerId, true);
        }
        m_hdCompareHidLayer = false;
    }
}

void PaintingRestoreWorkspace::onHdStrengthChanged(int percent, bool commit)
{
    if (!m_document || m_lastHdResultLayerId.isNull()) {
        return;
    }
    auto node = m_document->findNode(m_lastHdResultLayerId);
    if (!node) {
        return;
    }
    const float op = std::clamp(static_cast<float>(percent) / 100.0f, 0.0f, 1.0f);
    if (commit) {
        m_document->setNodeOpacity(m_lastHdResultLayerId, op);
    } else {
        m_document->previewNodeOpacity(m_lastHdResultLayerId, op);
    }
}

void PaintingRestoreWorkspace::syncHdResultLayerAvailability()
{
    if (m_lastHdResultLayerId.isNull()) {
        return;
    }
    if (!m_document || !m_document->findNode(m_lastHdResultLayerId)) {
        m_hdCompareHidLayer = false;
        m_lastHdResultLayerId = QUuid();
        if (auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore))) {
            hdTool->setResultLayerId(QUuid());
        }
    }
}

void PaintingRestoreWorkspace::onAnalyzeHdRestorePrompt()
{
    startHdRestoreJob(true);
}

void PaintingRestoreWorkspace::onExecuteHdRestore()
{
    startHdRestoreJob(false);
}

void PaintingRestoreWorkspace::onCancelHdRestore()
{
    ++m_hdJobToken;
    if (m_hdCancelFlag) {
        m_hdCancelFlag->store(true, std::memory_order_release);
        m_hdCancelFlag.reset();
    }
    const bool wasActive = m_pendingHdJob.active || m_hdWorkerBusy;
    m_hdWorkerBusy = false;
    if (m_pendingHdJob.active) {
        m_pendingHdJob = PendingHdJob{};
        if (m_aiPromptProvider && m_aiPromptProvider->isBusy()) {
            m_aiPromptProvider->cancelCurrent();
        }
        if (m_aiProvider && m_aiProvider->isBusy()) {
            m_aiProvider->cancelCurrent();
        }
    }
    if (auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore))) {
        hdTool->setBusyState(false);
    }
    if (wasActive && m_inspector) {
        m_inspector->setHdBusyState(false);
        m_inspector->setHdStatusMessage(QStringLiteral("已取消高清修复任务。"), false);
    }
}

bool PaintingRestoreWorkspace::startHdRestoreJob(bool promptOnly)
{
    if (!m_document || !m_aiProvider || !m_aiPromptProvider || isHdRestorePipelineBusy()) {
        return false;
    }
    if (isAiRestorePipelineBusy()) {
        if (m_inspector) {
            m_inspector->setHdStatusMessage(QStringLiteral("当前有「自动修复」任务正在执行，请等待完成或取消后再试"), true);
        }
        return false;
    }

    auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore));
    if (!hdTool) {
        return false;
    }

    if (hdTool->isComparingOriginal()) {
        hdTool->setComparingOriginal(false);
    }
    if (!m_document->hasVisibleContent()) {
        if (m_inspector) {
            m_inspector->setHdStatusMessage(QStringLiteral("当前画布无可见书画内容，无法执行高清修复。"), true);
        }
        return false;
    }

    QString userPrompt = hdTool->customPrompt().trimmed();
    // 若提示词仍是上一轮自动回显的指令且切换了修复模式，自动刷新，避免旧指令粘连
    if (!m_lastAutoHdPrompt.isEmpty() && userPrompt == m_lastAutoHdPrompt && hdTool->hdMode() != m_lastAutoHdMode) {
        m_lastAutoHdPrompt.clear();
        userPrompt.clear();
        hdTool->setCustomPrompt(QString());
    }
    const bool needVlPrompt = promptOnly || (hdTool->useVlAnalyze() && userPrompt.isEmpty());

    auto isLocalHost = [](const QString& endpointUrl) {
        const QString hostLower = QUrl(endpointUrl.trimmed()).host().trimmed().toLower();
        return hostLower == QStringLiteral("127.0.0.1")
            || hostLower == QStringLiteral("localhost")
            || hostLower == QStringLiteral("::1");
    };

    const ai::AiEndpointConfig editCfg = m_aiProvider->config();
    if (!promptOnly && editCfg.apiKey.trimmed().isEmpty() && !isLocalHost(editCfg.endpointUrl)) {
        if (m_inspector) {
            m_inspector->setHdStatusMessage(QStringLiteral("请先在「AI 配置」中填写火山方舟 ARK API Key"), true);
        }
        return false;
    }
    if (needVlPrompt) {
        const ai::AiRestorePromptConfig promptCfg = m_aiPromptProvider->config();
        if (promptCfg.apiKey.trimmed().isEmpty() && !isLocalHost(promptCfg.endpointUrl)) {
            if (m_inspector) {
                m_inspector->setHdStatusMessage(QStringLiteral("请先在「AI 配置」中填写火山方舟 ARK API Key"), true);
            }
            return false;
        }
    }

    const QSize origCanvasSize = m_document->canvasSize();
    const QRect fullCanvasRect(QPoint(0, 0), origCanvasSize);
    QRect srcCanvasRect = fullCanvasRect;
    const ai::HdRestoreScope scope = hdTool->scope();

    if (scope == ai::HdRestoreScope::CurrentViewport && m_canvasViewport && m_canvasViewport->viewportTransform()) {
        const auto* vt = m_canvasViewport->viewportTransform();
        const QRectF canvasScreen = vt->canvasRectInScreen();
        const QSize vpSize = vt->viewportSize();
        const QRectF visScreen = (vpSize.isValid() && !vpSize.isEmpty())
            ? canvasScreen.intersected(QRectF(0.0, 0.0, vpSize.width(), vpSize.height()))
            : canvasScreen;
        if (visScreen.isValid() && !visScreen.isEmpty() && canvasScreen.width() > 1.0 && canvasScreen.height() > 1.0) {
            const double u0 = (visScreen.left() - canvasScreen.left()) / canvasScreen.width();
            const double v0 = (visScreen.top() - canvasScreen.top()) / canvasScreen.height();
            const double u1 = (visScreen.right() - canvasScreen.left()) / canvasScreen.width();
            const double v1 = (visScreen.bottom() - canvasScreen.top()) / canvasScreen.height();
            const int x0 = std::clamp(static_cast<int>(std::floor(u0 * origCanvasSize.width())), 0, origCanvasSize.width() - 1);
            const int y0 = std::clamp(static_cast<int>(std::floor(v0 * origCanvasSize.height())), 0, origCanvasSize.height() - 1);
            const int x1 = std::clamp(static_cast<int>(std::ceil(u1 * origCanvasSize.width())) - 1, x0, origCanvasSize.width() - 1);
            const int y1 = std::clamp(static_cast<int>(std::ceil(v1 * origCanvasSize.height())) - 1, y0, origCanvasSize.height() - 1);
            const QRect visCanvas(QPoint(x0, y0), QPoint(x1, y1));
            if (visCanvas.width() >= 32 && visCanvas.height() >= 32) {
                srcCanvasRect = visCanvas;
            }
        }
    }

    const ai::HdRestoreResolutionPreset preset = hdTool->resolutionPreset();
    const QSize apiImageSize = algo::computeHdRestoreTargetSize(
        srcCanvasRect.size(),
        static_cast<algo::HdTargetResolution>(preset));

    const std::int64_t origArea = static_cast<std::int64_t>(origCanvasSize.width()) * origCanvasSize.height();
    const std::int64_t apiArea = static_cast<std::int64_t>(apiImageSize.width()) * apiImageSize.height();
    const bool willUpscaleCanvas = !promptOnly
        && (scope == ai::HdRestoreScope::FullImage)
        && hdTool->upscaleCanvasWhenHigher()
        && (preset != ai::HdRestoreResolutionPreset::Original)
        && (apiArea > static_cast<std::int64_t>(std::llround(origArea * 1.05)));

    const QSize finalCanvasSize = willUpscaleCanvas ? apiImageSize : origCanvasSize;
    const QRect finalPatchRect = (scope == ai::HdRestoreScope::FullImage)
        ? QRect(QPoint(0, 0), finalCanvasSize)
        : srcCanvasRect;

    // 主线程通过 Mipmap 按需高速捕获待修复图像（1GB TIF 毫秒级、零整图内存暴涨）
    constexpr int kMaxCaptureEdge = 3200;
    const int longestSrc = std::max(srcCanvasRect.width(), srcCanvasRect.height());
    const double captureScale = (longestSrc > kMaxCaptureEdge)
        ? (static_cast<double>(kMaxCaptureEdge) / static_cast<double>(longestSrc))
        : 1.0;
    doc::CompositeBuffer comp = m_document->projection()->compositeViewportRegion(
        *m_document, captureScale, srcCanvasRect);
    if (comp.isEmpty()) {
        if (m_inspector) {
            m_inspector->setHdStatusMessage(QStringLiteral("读取当前画面图像失败。"), true);
        }
        return false;
    }

    m_pendingHdJob = PendingHdJob{};
    m_pendingHdJob.active = true;
    m_pendingHdJob.promptOnly = promptOnly;
    m_pendingHdJob.mode = hdTool->hdMode();
    m_pendingHdJob.scope = scope;
    m_pendingHdJob.preset = preset;
    m_pendingHdJob.willUpscaleCanvas = willUpscaleCanvas;
    m_pendingHdJob.preserveTone = hdTool->preserveTone();
    m_pendingHdJob.needVlPrompt = needVlPrompt;
    m_pendingHdJob.strength01 = std::clamp(static_cast<float>(hdTool->strength()) / 100.0f, 0.01f, 1.0f);
    m_pendingHdJob.userPrompt = userPrompt;
    m_pendingHdJob.modelName = editCfg.model.trimmed().isEmpty()
        ? QStringLiteral("doubao-seedream-5-5-261028")
        : editCfg.model.trimmed();
    m_pendingHdJob.origCanvasSize = origCanvasSize;
    m_pendingHdJob.finalCanvasSize = finalCanvasSize;
    m_pendingHdJob.srcCanvasRect = srcCanvasRect;
    m_pendingHdJob.finalPatchRect = finalPatchRect;
    m_pendingHdJob.apiImageSize = apiImageSize;
    m_pendingHdJob.startMs = QDateTime::currentMSecsSinceEpoch();

    const std::uint64_t token = ++m_hdJobToken;
    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    m_hdCancelFlag = cancelFlag;
    m_hdWorkerBusy = true;

    const QString prepText = promptOnly
        ? QStringLiteral("正在准备画面进行 VL 画质诊断...")
        : QStringLiteral("正在后台准备 %1×%2 高清修复图像...")
              .arg(apiImageSize.width())
              .arg(apiImageSize.height());
    hdTool->setBusyState(true, prepText);
    if (m_inspector) {
        m_inspector->setHdBusyState(true, 5, prepText);
    }

    QPointer<PaintingRestoreWorkspace> weakSelf(this);
    const int compW = comp.width();
    const int compH = comp.height();
    std::vector<std::uint8_t> compPixels = std::move(comp.pixels);
    const QSize targetPatchSize = finalPatchRect.size();

    std::thread([weakSelf,
                 token,
                 cancelFlag,
                 compW,
                 compH,
                 compPixels = std::move(compPixels),
                 targetPatchSize,
                 needVlPrompt,
                 promptOnly]() mutable {
        if (cancelFlag->load(std::memory_order_acquire)) {
            return;
        }

        // 1. 构建用于后处理亚像素配准与低频色调保真的参考图（大图限制最大边 <= 3200px）
        const int refMaxEdge = 3200;
        int refW = targetPatchSize.width();
        int refH = targetPatchSize.height();
        if (std::max(refW, refH) > refMaxEdge) {
            const double sc = static_cast<double>(refMaxEdge) / static_cast<double>(std::max(refW, refH));
            refW = std::max(1, static_cast<int>(std::lround(refW * sc)));
            refH = std::max(1, static_cast<int>(std::lround(refH * sc)));
        }

        std::vector<std::uint8_t> refPremul;
        if (!promptOnly) {
            if (compW == refW && compH == refH) {
                refPremul = compPixels;
            } else {
                refPremul.resize(static_cast<std::size_t>(refW) * refH * 4U);
                algo::resizeRgba8Premul(
                    compPixels.data(), compW, compH, compW * 4, refW, refH, refPremul.data(), refW * 4);
            }
        }

        auto premulToFlatRgbImage = [](const std::uint8_t* premul, int w, int h) -> QImage {
            QImage out(w, h, QImage::Format_RGB888);
            constexpr int kBg = 242;
            for (int y = 0; y < h; ++y) {
                const std::uint8_t* srcRow = premul + static_cast<std::size_t>(y) * w * 4U;
                std::uint8_t* dstRow = out.scanLine(y);
                for (int x = 0; x < w; ++x) {
                    const int a = static_cast<int>(srcRow[x * 4 + 3]);
                    if (a == 255) {
                        dstRow[x * 3 + 0] = srcRow[x * 4 + 0];
                        dstRow[x * 3 + 1] = srcRow[x * 4 + 1];
                        dstRow[x * 3 + 2] = srcRow[x * 4 + 2];
                    } else if (a == 0) {
                        dstRow[x * 3 + 0] = kBg;
                        dstRow[x * 3 + 1] = kBg;
                        dstRow[x * 3 + 2] = kBg;
                    } else {
                        const int invA = 255 - a;
                        dstRow[x * 3 + 0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(srcRow[x * 4 + 0]) + (kBg * invA + 127) / 255, 0, 255));
                        dstRow[x * 3 + 1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(srcRow[x * 4 + 1]) + (kBg * invA + 127) / 255, 0, 255));
                        dstRow[x * 3 + 2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(srcRow[x * 4 + 2]) + (kBg * invA + 127) / 255, 0, 255));
                    }
                }
            }
            return out;
        };

        // 2. 编码上传给 Seedream 5.5 的干净输入图（保留原始清晰度 <= 2400px，让 Seedream 自行发挥超清重建能力）
        QByteArray uploadBytes;
        QString uploadMime;
        if (!promptOnly) {
            constexpr int kMaxUploadEdge = 2400;
            int upW = compW;
            int upH = compH;
            std::vector<std::uint8_t> upPremul;
            const std::uint8_t* upPtr = compPixels.data();
            if (std::max(upW, upH) > kMaxUploadEdge) {
                const double sc = static_cast<double>(kMaxUploadEdge) / static_cast<double>(std::max(upW, upH));
                upW = std::max(1, static_cast<int>(std::lround(upW * sc)));
                upH = std::max(1, static_cast<int>(std::lround(upH * sc)));
                upPremul.resize(static_cast<std::size_t>(upW) * upH * 4U);
                algo::resizeRgba8Premul(compPixels.data(), compW, compH, compW * 4, upW, upH, upPremul.data(), upW * 4);
                upPtr = upPremul.data();
            }
            const QImage upRgb = premulToFlatRgbImage(upPtr, upW, upH);
            QBuffer buf(&uploadBytes);
            buf.open(QIODevice::WriteOnly);
            if (static_cast<std::int64_t>(upW) * upH <= 2200000LL) {
                upRgb.save(&buf, "PNG");
                uploadMime = QStringLiteral("image/png");
            } else {
                upRgb.save(&buf, "JPEG", 95);
                uploadMime = QStringLiteral("image/jpeg");
            }
        }

        // 3. 编码发给 VL 诊断的紧凑缩略图（<= 1280px JPEG，秒级上传）
        QByteArray vlBytes;
        if (needVlPrompt) {
            constexpr int kMaxVlEdge = 1280;
            int vlW = compW;
            int vlH = compH;
            std::vector<std::uint8_t> vlPremul;
            const std::uint8_t* vlPtr = compPixels.data();
            if (std::max(vlW, vlH) > kMaxVlEdge) {
                const double sc = static_cast<double>(kMaxVlEdge) / static_cast<double>(std::max(vlW, vlH));
                vlW = std::max(1, static_cast<int>(std::lround(vlW * sc)));
                vlH = std::max(1, static_cast<int>(std::lround(vlH * sc)));
                vlPremul.resize(static_cast<std::size_t>(vlW) * vlH * 4U);
                algo::resizeRgba8Premul(compPixels.data(), compW, compH, compW * 4, vlW, vlH, vlPremul.data(), vlW * 4);
                vlPtr = vlPremul.data();
            }
            const QImage vlRgb = premulToFlatRgbImage(vlPtr, vlW, vlH);
            QBuffer buf(&vlBytes);
            buf.open(QIODevice::WriteOnly);
            vlRgb.save(&buf, "JPEG", 90);
        }

        if (cancelFlag->load(std::memory_order_acquire)) {
            return;
        }

        QMetaObject::invokeMethod(
            qApp,
            [weakSelf,
             token,
             uploadBytes = std::move(uploadBytes),
             uploadMime,
             vlBytes = std::move(vlBytes),
             refPremul = std::move(refPremul)]() mutable {
                if (!weakSelf || token != weakSelf->m_hdJobToken || !weakSelf->m_pendingHdJob.active) {
                    return;
                }
                weakSelf->m_hdWorkerBusy = false;
                weakSelf->m_pendingHdJob.uploadImageBytes = std::move(uploadBytes);
                weakSelf->m_pendingHdJob.uploadImageMime = uploadMime;
                weakSelf->m_pendingHdJob.refTargetRgba8Premul = std::move(refPremul);

                if (weakSelf->m_pendingHdJob.needVlPrompt) {
                    ai::AiRestorePromptRequest pReq;
                    pReq.imageBytes = std::move(vlBytes);
                    pReq.mimeType = QStringLiteral("image/jpeg");
                    pReq.scene = ai::RestorePromptScene::HdEnhance;
                    pReq.hdMode = weakSelf->m_pendingHdJob.mode;
                    pReq.userGuidance = weakSelf->m_pendingHdJob.userPrompt;
                    pReq.enableReasoning = true;
                    weakSelf->m_aiPromptProvider->submitGeneratePrompt(pReq);
                } else {
                    const QString finalPrompt = weakSelf->m_pendingHdJob.userPrompt.isEmpty()
                        ? ai::OnlineApiRestorePromptProvider::defaultHdEnhanceDirectPrompt(weakSelf->m_pendingHdJob.mode)
                        : weakSelf->m_pendingHdJob.userPrompt;
                    weakSelf->dispatchHdRestoreStage2(finalPrompt);
                }
            },
            Qt::QueuedConnection);
    }).detach();

    return true;
}

void PaintingRestoreWorkspace::dispatchHdRestoreStage2(const QString& prompt)
{
    if (!m_pendingHdJob.active || !m_aiProvider) {
        return;
    }

    const QString finalPrompt = prompt.trimmed().isEmpty()
        ? ai::OnlineApiRestorePromptProvider::defaultHdEnhanceDirectPrompt(m_pendingHdJob.mode)
        : prompt.trimmed();

    ai::AiRestoreRequest req;
    req.roiImagePng = std::move(m_pendingHdJob.uploadImageBytes);
    req.roiImageMimeType = m_pendingHdJob.uploadImageMime;
    req.roiBounds = m_pendingHdJob.srcCanvasRect;
    req.apiImageSize = m_pendingHdJob.apiImageSize;
    req.prompt = finalPrompt;
    req.strength = 0.75f;

    m_aiProvider->submitRestore(req);
}

void PaintingRestoreWorkspace::onHdPromptProgress(int percent, const QString& statusText)
{
    if (!m_pendingHdJob.active) {
        return;
    }
    const int pct = m_pendingHdJob.promptOnly
        ? std::clamp(percent, 8, 96)
        : (8 + (std::clamp(percent, 0, 100) * 30) / 100);
    const QString text = m_pendingHdJob.promptOnly
        ? (statusText.trimmed().isEmpty() ? QStringLiteral("正在诊断画质并生成高清修复指令...") : statusText.trimmed())
        : (statusText.trimmed().isEmpty()
               ? QStringLiteral("步骤 1/2：正在诊断画质并生成高清修复指令...")
               : QStringLiteral("步骤 1/2：%1").arg(statusText.trimmed()));
    if (auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore))) {
        hdTool->setBusyState(true, text);
    }
    if (m_inspector) {
        m_inspector->setHdBusyState(true, pct, text);
    }
}

void PaintingRestoreWorkspace::onHdPromptCompleted(const ai::AiRestorePromptResult& result)
{
    if (!m_pendingHdJob.active) {
        return;
    }
    auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore));
    if (result.cancelled) {
        onCancelHdRestore();
        return;
    }

    if (!result.ok || result.generatedPrompt.trimmed().isEmpty()) {
        const QString err = result.errorMessage.trimmed().isEmpty()
            ? QStringLiteral("生成高清诊断指令失败，请检查网络与 AI 配置。")
            : QStringLiteral("生成高清诊断指令失败：%1").arg(result.errorMessage.trimmed());
        onCancelHdRestore();
        if (m_inspector) {
            m_inspector->setHdStatusMessage(err, true);
        }
        return;
    }

    const QString generatedPrompt = result.generatedPrompt.trimmed();
    m_lastAutoHdPrompt = generatedPrompt;
    m_lastAutoHdMode = m_pendingHdJob.mode;
    if (hdTool) {
        hdTool->setCustomPrompt(generatedPrompt);
    }

    if (m_pendingHdJob.promptOnly) {
        m_pendingHdJob = PendingHdJob{};
        if (hdTool) {
            hdTool->setBusyState(false);
        }
        if (m_inspector) {
            m_inspector->setHdBusyState(false);
            m_inspector->setHdStatusMessage(QStringLiteral("高清诊断指令已生成，可微调后点击「执行高清修复」"), false);
        }
        return;
    }

    const QString stage2Text = QStringLiteral("步骤 2/2：正在调用 %1 执行 %2×%3 高清像素重建...")
                                   .arg(m_pendingHdJob.modelName)
                                   .arg(m_pendingHdJob.apiImageSize.width())
                                   .arg(m_pendingHdJob.apiImageSize.height());
    if (hdTool) {
        hdTool->setBusyState(true, stage2Text);
    }
    if (m_inspector) {
        m_inspector->setHdBusyState(true, 40, stage2Text);
    }
    dispatchHdRestoreStage2(generatedPrompt);
}

void PaintingRestoreWorkspace::onHdRestoreProgress(int percent, const QString& statusText)
{
    if (!m_pendingHdJob.active) {
        return;
    }
    const int clamped = std::clamp(percent, 0, 100);
    const int displayPct = m_pendingHdJob.needVlPrompt
        ? (40 + (clamped * 48) / 100)
        : (10 + (clamped * 78) / 100);
    const QString text = (m_pendingHdJob.needVlPrompt && !statusText.trimmed().isEmpty())
        ? QStringLiteral("步骤 2/2：%1").arg(statusText.trimmed())
        : statusText;
    if (auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore))) {
        hdTool->setBusyState(true, text);
    }
    if (m_inspector) {
        m_inspector->setHdBusyState(true, displayPct, text);
    }
}

void PaintingRestoreWorkspace::onHdRestoreCompleted(const ai::AiRestoreResult& result)
{
    if (!m_pendingHdJob.active) {
        return;
    }
    auto* hdTool = dynamic_cast<editor::HdRestoreTool*>(m_toolManager->tool(editor::ToolId::HdRestore));

    if (!result.ok) {
        const QString err = result.errorMessage.trimmed().isEmpty()
            ? QStringLiteral("高清修复请求失败。")
            : result.errorMessage.trimmed();
        onCancelHdRestore();
        if (m_inspector) {
            m_inspector->setHdStatusMessage(err, true);
        }
        return;
    }

    if (!m_document || m_document->canvasSize() != m_pendingHdJob.origCanvasSize) {
        onCancelHdRestore();
        return;
    }

    const QString postText = QStringLiteral("正在后台执行亚像素配准、色调锚定与分块写入...");
    if (hdTool) {
        hdTool->setBusyState(true, postText);
    }
    if (m_inspector) {
        m_inspector->setHdBusyState(true, 90, postText);
    }

    const std::uint64_t token = m_hdJobToken;
    auto cancelFlag = m_hdCancelFlag;
    QPointer<PaintingRestoreWorkspace> weakSelf(this);
    const QByteArray restoredBytes = result.restoredImagePng;
    PendingHdJob job = std::move(m_pendingHdJob);
    m_pendingHdJob = PendingHdJob{};
    m_hdWorkerBusy = true;

    std::thread([weakSelf, token, cancelFlag, restoredBytes, job = std::move(job)]() mutable {
        if (cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
            return;
        }

        QImage decoded = QImage::fromData(restoredBytes);
        if (decoded.isNull()) {
            QMetaObject::invokeMethod(
                qApp,
                [weakSelf, token]() {
                    if (!weakSelf || token != weakSelf->m_hdJobToken) {
                        return;
                    }
                    weakSelf->m_hdWorkerBusy = false;
                    weakSelf->m_hdCancelFlag.reset();
                    if (auto* t = dynamic_cast<editor::HdRestoreTool*>(weakSelf->m_toolManager->tool(editor::ToolId::HdRestore))) {
                        t->setBusyState(false);
                    }
                    if (weakSelf->m_inspector) {
                        weakSelf->m_inspector->setHdBusyState(false);
                        weakSelf->m_inspector->setHdStatusMessage(QStringLiteral("高清修复返回图像解码失败。"), true);
                    }
                },
                Qt::QueuedConnection);
            return;
        }

        // 1. 保持比例中心裁剪并 Lanczos4 精确定位至目标尺寸
        const QSize targetSize = job.finalPatchRect.size();
        const double targetAspect = static_cast<double>(targetSize.width()) / static_cast<double>(std::max(1, targetSize.height()));
        const double decAspect = static_cast<double>(decoded.width()) / static_cast<double>(std::max(1, decoded.height()));
        if (std::fabs(decAspect - targetAspect) > 0.01) {
            if (decAspect > targetAspect) {
                const int keepW = std::clamp(static_cast<int>(std::lround(decoded.height() * targetAspect)), 1, decoded.width());
                decoded = decoded.copy((decoded.width() - keepW) / 2, 0, keepW, decoded.height());
            } else {
                const int keepH = std::clamp(static_cast<int>(std::lround(decoded.width() / targetAspect)), 1, decoded.height());
                decoded = decoded.copy(0, (decoded.height() - keepH) / 2, decoded.width(), keepH);
            }
        }

        QImage premulDecoded = (decoded.format() == QImage::Format_RGBA8888_Premultiplied)
            ? decoded
            : decoded.convertToFormat(QImage::Format_RGBA8888_Premultiplied);

        // 对超大图（> 3200px）在 <= 3200px 工作分辨率下完成配准与色调锚定后再放大写入，避免 1GB 峰值内存
        const int workW = (std::max(targetSize.width(), targetSize.height()) > 3200)
            ? static_cast<int>(std::lround(targetSize.width() * (3200.0 / std::max(targetSize.width(), targetSize.height()))))
            : targetSize.width();
        const int workH = (std::max(targetSize.width(), targetSize.height()) > 3200)
            ? static_cast<int>(std::lround(targetSize.height() * (3200.0 / std::max(targetSize.width(), targetSize.height()))))
            : targetSize.height();

        std::vector<std::uint8_t> workHd(static_cast<std::size_t>(workW) * workH * 4U, 0);
        if (premulDecoded.width() == workW && premulDecoded.height() == workH) {
            for (int y = 0; y < workH; ++y) {
                std::memcpy(
                    workHd.data() + static_cast<std::size_t>(y) * workW * 4U,
                    premulDecoded.constScanLine(y),
                    static_cast<std::size_t>(workW) * 4U);
            }
        } else {
            algo::resizeRgba8Premul(
                premulDecoded.constBits(),
                premulDecoded.width(),
                premulDecoded.height(),
                premulDecoded.bytesPerLine(),
                workW,
                workH,
                workHd.data(),
                workW * 4);
        }

        double shiftX = 0.0;
        double shiftY = 0.0;
        if (job.refTargetRgba8Premul.size() == workHd.size()) {
            algo::alignHdRestoredFullImage(
                job.refTargetRgba8Premul.data(),
                workHd.data(),
                workW,
                workH,
                &shiftX,
                &shiftY);
            if (job.preserveTone) {
                algo::anchorHdLowFreqToneToOriginal(
                    job.refTargetRgba8Premul.data(),
                    workHd.data(),
                    workW,
                    workH,
                    0.82f);
            }
        }

        if (cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
            return;
        }

        // 2. 若是「仅当前视口」模式，对严格位于画布内部的四边施加余弦羽化，缩小看全景零矩形接缝
        const bool featherLeft = (job.scope == ai::HdRestoreScope::CurrentViewport) && (job.finalPatchRect.left() > 0);
        const bool featherTop = (job.scope == ai::HdRestoreScope::CurrentViewport) && (job.finalPatchRect.top() > 0);
        const bool featherRight = (job.scope == ai::HdRestoreScope::CurrentViewport)
            && (job.finalPatchRect.right() + 1 < job.finalCanvasSize.width());
        const bool featherBottom = (job.scope == ai::HdRestoreScope::CurrentViewport)
            && (job.finalPatchRect.bottom() + 1 < job.finalCanvasSize.height());

        auto hdDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
        if (workW == targetSize.width() && workH == targetSize.height()) {
            if (featherLeft || featherTop || featherRight || featherBottom) {
                const int fPx = std::clamp(std::min(workW, workH) / 16, 12, 36);
                algo::applyViewportEdgeFeatherAlpha(
                    workHd.data(), workW, workH, workW * 4, featherLeft, featherTop, featherRight, featherBottom, fPx);
            }
            hdDevice->writeRect(job.finalPatchRect, workHd.data(), workW * 4);
        } else {
            // 超大画布：按分带逐行 Lanczos4 放回目标矩形，控制内存峰值
            std::vector<std::uint8_t> finalBuf(static_cast<std::size_t>(targetSize.width()) * targetSize.height() * 4U);
            algo::resizeRgba8Premul(
                workHd.data(), workW, workH, workW * 4,
                targetSize.width(), targetSize.height(), finalBuf.data(), targetSize.width() * 4);
            if (featherLeft || featherTop || featherRight || featherBottom) {
                const int fPx = std::clamp(std::min(targetSize.width(), targetSize.height()) / 16, 16, 48);
                algo::applyViewportEdgeFeatherAlpha(
                    finalBuf.data(), targetSize.width(), targetSize.height(), targetSize.width() * 4,
                    featherLeft, featherTop, featherRight, featherBottom, fPx);
            }
            hdDevice->writeRect(job.finalPatchRect, finalBuf.data(), targetSize.width() * 4);
        }

        const qint64 elapsedMs = std::max<qint64>(1, QDateTime::currentMSecsSinceEpoch() - job.startMs);
        QMetaObject::invokeMethod(
            qApp,
            [weakSelf, token, job = std::move(job), hdDevice = std::move(hdDevice), shiftX, shiftY, elapsedMs]() mutable {
                if (!weakSelf || token != weakSelf->m_hdJobToken) {
                    return;
                }
                weakSelf->m_hdWorkerBusy = false;
                weakSelf->m_hdCancelFlag.reset();

                auto* t = dynamic_cast<editor::HdRestoreTool*>(
                    weakSelf->m_toolManager->tool(editor::ToolId::HdRestore));
                if (t) {
                    t->setBusyState(false);
                }
                if (weakSelf->m_inspector) {
                    weakSelf->m_inspector->setHdBusyState(false);
                }

                if (!weakSelf->m_document || weakSelf->m_document->canvasSize() != job.origCanvasSize) {
                    return;
                }

                QString tag = QStringLiteral("高清修复");
                if (job.scope == ai::HdRestoreScope::CurrentViewport) {
                    tag = QStringLiteral("高清修复 (视口 %1×%2)")
                              .arg(job.finalPatchRect.width())
                              .arg(job.finalPatchRect.height());
                } else if (job.willUpscaleCanvas) {
                    tag = QStringLiteral("高清修复 (%1×%2)")
                              .arg(job.finalCanvasSize.width())
                              .arg(job.finalCanvasSize.height());
                } else if (job.preset == ai::HdRestoreResolutionPreset::Res3K) {
                    tag = QStringLiteral("高清修复 (3K)");
                } else if (job.preset == ai::HdRestoreResolutionPreset::Res2K) {
                    tag = QStringLiteral("高清修复 (2K)");
                }

                QUuid createdId;
                const bool applied = weakSelf->m_document->applyHdRestoreResult(
                    job.finalCanvasSize,
                    std::move(hdDevice),
                    job.strength01,
                    tag,
                    &createdId);

                if (!applied || createdId.isNull()) {
                    if (weakSelf->m_inspector) {
                        weakSelf->m_inspector->setHdStatusMessage(QStringLiteral("应用高清修复结果失败。"), true);
                    }
                    return;
                }

                if (job.willUpscaleCanvas && weakSelf->m_canvasViewport) {
                    weakSelf->m_canvasViewport->fitToViewport();
                }

                weakSelf->m_lastHdResultLayerId = createdId;
                weakSelf->m_hdCompareHidLayer = false;
                if (t) {
                    t->setResultLayerId(createdId);
                    t->setInteractionMode(editor::HdRestoreInteractionMode::Review);
                    t->setCurtainRatio(0.5);
                    t->setCurtainEnabled(true); // 完成后自动开启卷帘分屏对比
                }

                QString summary = job.willUpscaleCanvas
                    ? QStringLiteral("高清修复完成：画布已超分至 %1×%2（耗时 %3 s），拖动画布卷帘可对比细节。")
                          .arg(job.finalCanvasSize.width())
                          .arg(job.finalCanvasSize.height())
                          .arg(static_cast<double>(elapsedMs) / 1000.0, 0, 'f', 1)
                    : QStringLiteral("高清修复完成（输出 %1×%2，耗时 %3 s），拖动画布卷帘可对比前后效果。")
                          .arg(job.apiImageSize.width())
                          .arg(job.apiImageSize.height())
                          .arg(static_cast<double>(elapsedMs) / 1000.0, 0, 'f', 1);
                if (std::hypot(shiftX, shiftY) >= 0.3) {
                    summary += QStringLiteral("（已自动对齐偏移 %1,%2 px）")
                                   .arg(shiftX, 0, 'f', 1)
                                   .arg(shiftY, 0, 'f', 1);
                }
                if (weakSelf->m_inspector) {
                    weakSelf->m_inspector->setHdStatusMessage(summary, false);
                }
            },
            Qt::QueuedConnection);
    }).detach();
}

} // namespace yh::mod
