#include "editor_kit/tools/AiRestoreTool.h"

#include "document/Document.h"
#include "editor_kit/canvas/ViewportTransform.h"

#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <vector>

namespace yh::editor {

namespace {

int stepAiBrushDiameter(int current, bool increase) noexcept
{
    if (increase) {
        if (current < 10) return current + 1;
        if (current < 50) return std::min(500, current + 5);
        if (current < 100) return std::min(500, current + 10);
        return std::min(500, current + 25);
    }
    if (current <= 10) return std::max(5, current - 1);
    if (current <= 50) return std::max(5, current - 5);
    if (current <= 100) return std::max(5, current - 10);
    return std::max(5, current - 25);
}

} // namespace

AiRestoreTool::AiRestoreTool(QObject* parent)
    : QObject(parent)
{
}

QCursor AiRestoreTool::hoverCursor(const ToolContext& /*ctx*/, const QPointF& /*canvasPos*/) const
{
    return m_busy ? Qt::WaitCursor : Qt::CrossCursor;
}

void AiRestoreTool::onActivate(const ToolContext& /*ctx*/)
{
    m_statusHint.clear();
    emit overlayUpdated();
}

void AiRestoreTool::onDeactivate(const ToolContext& /*ctx*/)
{
    m_dragging = false;
    m_hasHover = false;
    m_statusHint.clear();
    emit overlayUpdated();
}

void AiRestoreTool::setDiameter(int px)
{
    const int clamped = std::clamp(px, 5, 500);
    if (m_diameter == clamped) {
        return;
    }
    m_diameter = clamped;
    m_brushMaskDirty = true;
    emit parametersChanged();
    emit overlayUpdated();
}

void AiRestoreTool::setHardness(int percent)
{
    const int clamped = std::clamp(percent, 0, 100);
    if (m_hardness == clamped) {
        return;
    }
    m_hardness = clamped;
    m_brushMaskDirty = true;
    emit parametersChanged();
    emit overlayUpdated();
}

void AiRestoreTool::setSpacing(int percent)
{
    const int clamped = std::clamp(percent, 1, 100);
    if (m_spacing == clamped) {
        return;
    }
    m_spacing = clamped;
    emit parametersChanged();
}

void AiRestoreTool::setEraseMode(bool enabled)
{
    if (m_eraseMode == enabled) {
        return;
    }
    m_eraseMode = enabled;
    emit parametersChanged();
    emit overlayUpdated();
}

void AiRestoreTool::setFeatherRadius(int px)
{
    const int clamped = std::clamp(px, 0, 32);
    if (m_featherRadius == clamped) {
        return;
    }
    m_featherRadius = clamped;
    emit parametersChanged();
}

void AiRestoreTool::setOpacity(int percent)
{
    const int clamped = std::clamp(percent, 1, 100);
    if (m_opacity == clamped) {
        return;
    }
    m_opacity = clamped;
    emit parametersChanged();
}

void AiRestoreTool::setSeamlessColorMatch(bool enabled)
{
    if (m_seamlessColorMatch == enabled) {
        return;
    }
    m_seamlessColorMatch = enabled;
    emit parametersChanged();
}

void AiRestoreTool::setOutputToNewLayer(bool enabled)
{
    if (m_outputToNewLayer == enabled) {
        return;
    }
    m_outputToNewLayer = enabled;
    emit parametersChanged();
}

void AiRestoreTool::setCustomPrompt(const QString& prompt)
{
    if (m_customPrompt == prompt) {
        return;
    }
    m_customPrompt = prompt;
    emit parametersChanged();
}

QRect AiRestoreTool::computeExpandedContextRoi(const QRect& maskBounds, const QSize& canvasSize)
{
    const QRect canvasRect(QPoint(0, 0), canvasSize);
    const QRect clampedMask = maskBounds.intersected(canvasRect);
    if (clampedMask.isEmpty() || canvasRect.isEmpty()) {
        return {};
    }

    // 自适应上下文窗口策略（兼顾小图与 1GB 超大图）：
    // 1) 极小涂抹（maskSpan < 80）：保留充分周边结构参考（至少 ~520px）且避免在过大幅面中失去注意力；
    // 2) 中等涂抹（80..1800）：适度扩边并在画布允许时优先凑满 >= 921,600 px（约 1K）并对齐 16 倍数，
    //    使发给 Seedream 5.5 的 ROI 实现 1:1 零放大、零缩小、零拉伸；
    // 3) 超大涂抹（> 1800）：收敛扩边比例，充分利用 Seedream 5.5 原生 3K 上限，避免无谓降采样变糊。
    const int maskW = clampedMask.width();
    const int maskH = clampedMask.height();
    const int maskSpan = std::max(maskW, maskH);

    int pad = 240;
    if (maskSpan < 80) {
        pad = std::max(240, static_cast<int>(std::lround(static_cast<double>(maskSpan) * 2.5)));
    } else if (maskSpan <= 1800) {
        pad = std::clamp(static_cast<int>(std::lround(static_cast<double>(maskSpan) * 0.75)), 240, 512);
    } else {
        pad = std::clamp(static_cast<int>(std::lround(static_cast<double>(maskSpan) * 0.35)), 256, 512);
    }

    int targetW = std::min(canvasRect.width(), maskW + pad * 2);
    int targetH = std::min(canvasRect.height(), maskH + pad * 2);

    constexpr std::int64_t kSeedreamMinPixels = 921600LL;
    constexpr double kNativeTargetPixels = 1048576.0; // 1024 * 1024
    const std::int64_t curArea = static_cast<std::int64_t>(targetW) * static_cast<std::int64_t>(targetH);
    const std::int64_t canvasArea = static_cast<std::int64_t>(canvasRect.width())
        * static_cast<std::int64_t>(canvasRect.height());
    if (maskSpan >= 80 && curArea < kSeedreamMinPixels && canvasArea >= kSeedreamMinPixels) {
        const double grow = std::sqrt(kNativeTargetPixels / static_cast<double>(std::max<std::int64_t>(1, curArea)));
        targetW = std::min(canvasRect.width(), static_cast<int>(std::ceil(static_cast<double>(targetW) * grow)));
        targetH = std::min(canvasRect.height(), static_cast<int>(std::ceil(static_cast<double>(targetH) * grow)));
        while (static_cast<std::int64_t>(targetW) * static_cast<std::int64_t>(targetH) < kSeedreamMinPixels
               && (targetW < canvasRect.width() || targetH < canvasRect.height())) {
            if (targetW <= targetH && targetW < canvasRect.width()) {
                targetW = std::min(canvasRect.width(), targetW + 16);
            } else if (targetH < canvasRect.height()) {
                targetH = std::min(canvasRect.height(), targetH + 16);
            } else {
                targetW = std::min(canvasRect.width(), targetW + 16);
            }
        }
    }

    auto snapUp16InCanvas = [](int val, int limit) {
        if (val >= limit || limit < 16) {
            return std::min(val, limit);
        }
        const int up = ((val + 15) / 16) * 16;
        return (up <= limit) ? up : std::min(val, limit);
    };
    targetW = snapUp16InCanvas(targetW, canvasRect.width());
    targetH = snapUp16InCanvas(targetH, canvasRect.height());

    int left = clampedMask.center().x() - targetW / 2;
    int top = clampedMask.center().y() - targetH / 2;
    if (left < 0) {
        left = 0;
    } else if (left + targetW > canvasRect.width()) {
        left = canvasRect.width() - targetW;
    }
    if (top < 0) {
        top = 0;
    } else if (top + targetH > canvasRect.height()) {
        top = canvasRect.height() - targetH;
    }

    return QRect(left, top, targetW, targetH).intersected(canvasRect);
}

std::shared_ptr<core::PaintDevice> AiRestoreTool::maskDeviceSnapshot() const
{
    return m_maskDevice ? m_maskDevice->cloneShallow() : nullptr;
}

void AiRestoreTool::clearMask()
{
    const bool hadMask = hasMask();
    m_dragging = false;
    m_maskDevice.reset();
    m_maskBounds = QRect();
    m_hasLastStrokeEnd = false;
    m_statusHint.clear();
    if (hadMask) {
        emit maskChanged();
    }
    emit overlayUpdated();
}

bool AiRestoreTool::loadMaskFromDocumentSelection(const doc::Document& doc)
{
    if (m_busy || !doc.selection() || doc.selection()->isEmpty() || !doc.selection()->alphaDevice()) {
        return false;
    }
    const QRect selBounds = doc.selection()->bounds().intersected(QRect(QPoint(0, 0), doc.canvasSize()));
    if (selBounds.isEmpty()) {
        return false;
    }

    m_maskDevice = doc.selection()->alphaDevice()->cloneShallow();
    m_maskBounds = selBounds;
    m_hasLastStrokeEnd = false;
    m_statusHint.clear();
    emit maskChanged();
    emit overlayUpdated();
    return true;
}

void AiRestoreTool::setBusyState(bool busy, const QString& statusText)
{
    m_busy = busy;
    m_busyStatusText = busy ? statusText : QString();
    if (busy) {
        m_dragging = false;
        m_statusHint.clear();
    }
    emit overlayUpdated();
}

void AiRestoreTool::setStatusHint(const QString& hint)
{
    m_statusHint = hint;
    emit overlayUpdated();
}

void AiRestoreTool::ensureBrushMaskCache()
{
    if (m_brushMaskDirty || m_brushMaskCache.size != m_diameter) {
        m_brushMaskCache = algo::buildRadialBrushMask(m_diameter, static_cast<float>(m_hardness) / 100.0f);
        m_brushMaskDirty = false;
    }
}

void AiRestoreTool::recomputeMaskBounds()
{
    if (!m_maskDevice || m_maskDevice->allocatedTileCount() == 0U) {
        m_maskBounds = QRect();
        return;
    }

    const QRect tileBounds = m_maskDevice->exactBounds();
    if (tileBounds.isEmpty()) {
        m_maskBounds = QRect();
        m_maskDevice.reset();
        return;
    }

    const core::TileCoord startTile = core::PaintDevice::pixelToTile(tileBounds.left(), tileBounds.top());
    const core::TileCoord endTile = core::PaintDevice::pixelToTile(tileBounds.right(), tileBounds.bottom());

    int minX = INT_MAX;
    int minY = INT_MAX;
    int maxX = INT_MIN;
    int maxY = INT_MIN;

    for (int ty = startTile.y; ty <= endTile.y; ++ty) {
        for (int tx = startTile.x; tx <= endTile.x; ++tx) {
            auto tile = m_maskDevice->tileForRead(core::TileCoord{tx, ty});
            if (!tile) {
                continue;
            }
            const std::uint8_t* data = tile->data();
            const int baseX = tx * core::kTileSize;
            const int baseY = ty * core::kTileSize;
            for (int ly = 0; ly < core::kTileSize; ++ly) {
                const std::uint8_t* row = data + static_cast<std::size_t>(ly) * core::kTileSize;
                for (int lx = 0; lx < core::kTileSize; ++lx) {
                    if (row[lx] > 0) {
                        const int px = baseX + lx;
                        const int py = baseY + ly;
                        minX = std::min(minX, px);
                        minY = std::min(minY, py);
                        maxX = std::max(maxX, px);
                        maxY = std::max(maxY, py);
                    }
                }
            }
        }
    }

    if (minX <= maxX && minY <= maxY) {
        m_maskBounds = QRect(QPoint(minX, minY), QPoint(maxX, maxY));
    } else {
        m_maskBounds = QRect();
        m_maskDevice.reset();
    }
}

void AiRestoreTool::applyDabToMask(const ToolContext& ctx, const QPointF& centerCanvas, bool erase)
{
    if (!ctx.document) {
        return;
    }
    if (!m_maskDevice) {
        if (erase) {
            return;
        }
        m_maskDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
    }

    ensureBrushMaskCache();
    const int size = m_brushMaskCache.size;
    if (size <= 0 || m_brushMaskCache.alpha.empty()) {
        return;
    }

    const QRect canvasRect(QPoint(0, 0), ctx.document->canvasSize());
    const int rawLeft = static_cast<int>(std::floor(centerCanvas.x() - static_cast<double>(size) * 0.5 + 0.5));
    const int rawTop = static_cast<int>(std::floor(centerCanvas.y() - static_cast<double>(size) * 0.5 + 0.5));
    const QRect dabRect = QRect(rawLeft, rawTop, size, size).intersected(canvasRect);
    if (dabRect.isEmpty()) {
        return;
    }

    const int w = dabRect.width();
    const int h = dabRect.height();
    const int offX = dabRect.left() - rawLeft;
    const int offY = dabRect.top() - rawTop;

    std::vector<std::uint8_t> existing(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
    m_maskDevice->readRect(dabRect, existing.data(), w);

    bool anyChanged = false;
    for (int y = 0; y < h; ++y) {
        std::uint8_t* dstRow = existing.data() + static_cast<std::size_t>(y) * w;
        const std::uint8_t* srcRow = m_brushMaskCache.alpha.data()
            + static_cast<std::size_t>(y + offY) * static_cast<std::size_t>(size) + offX;
        for (int x = 0; x < w; ++x) {
            const std::uint8_t brushA = srcRow[x];
            if (brushA == 0) {
                continue;
            }
            const std::uint8_t oldV = dstRow[x];
            std::uint8_t newV = oldV;
            if (erase) {
                const std::uint32_t keep = 255U - brushA;
                newV = static_cast<std::uint8_t>((static_cast<std::uint32_t>(oldV) * keep + 127U) / 255U);
            } else if (brushA > oldV) {
                newV = brushA;
            }
            if (newV != oldV) {
                dstRow[x] = newV;
                anyChanged = true;
            }
        }
    }

    if (!anyChanged) {
        return;
    }

    m_maskDevice->writeRect(dabRect, existing.data(), w);
    if (!erase) {
        m_maskBounds = m_maskBounds.isEmpty() ? dabRect : m_maskBounds.united(dabRect);
    }
}

void AiRestoreTool::applyLineToMask(
    const ToolContext& ctx,
    const QPointF& fromCanvas,
    const QPointF& toCanvas,
    bool erase)
{
    const double dx = toCanvas.x() - fromCanvas.x();
    const double dy = toCanvas.y() - fromCanvas.y();
    const double segLen = std::hypot(dx, dy);
    if (segLen < 1e-4) {
        return;
    }

    const double stepPx = std::max(1.0, static_cast<double>(m_diameter) * static_cast<double>(m_spacing) / 100.0);
    double d = stepPx - m_distanceRemainder;
    while (d <= segLen) {
        const double t = d / segLen;
        const QPointF pos(fromCanvas.x() + dx * t, fromCanvas.y() + dy * t);
        applyDabToMask(ctx, pos, erase);
        d += stepPx;
    }
    m_distanceRemainder = segLen - (d - stepPx);
}

void AiRestoreTool::onPointerPress(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers mods)
{
    if (!ctx.document || m_busy) {
        return;
    }

    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (btn != Qt::LeftButton) {
        return;
    }

    if (!ctx.document->hasVisibleContent()) {
        m_statusHint = QStringLiteral("当前画布无可见图像内容，请先打开或绘制书画图像");
        emit overlayUpdated();
        return;
    }

    m_statusHint.clear();
    m_dragging = true;
    m_dragErasing = m_eraseMode || ((mods & Qt::AltModifier) != 0);
    m_distanceRemainder = 0.0;

    if ((mods & Qt::ShiftModifier) != 0 && m_hasLastStrokeEnd) {
        applyLineToMask(ctx, m_lastStrokeEnd, canvasPos, m_dragErasing);
    } else {
        applyDabToMask(ctx, canvasPos, m_dragErasing);
    }

    m_lastDabPos = canvasPos;
    emit maskChanged();
    emit overlayUpdated();
}

void AiRestoreTool::onPointerMove(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButtons btns,
    Qt::KeyboardModifiers /*mods*/)
{
    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (m_dragging && !m_busy && (btns & Qt::LeftButton)) {
        applyLineToMask(ctx, m_lastDabPos, canvasPos, m_dragErasing);
        m_lastDabPos = canvasPos;
    }

    emit overlayUpdated();
}

void AiRestoreTool::onPointerRelease(
    const ToolContext& /*ctx*/,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    if (btn != Qt::LeftButton || !m_dragging) {
        return;
    }

    m_dragging = false;
    m_lastStrokeEnd = canvasPos;
    m_hasLastStrokeEnd = true;

    if (m_dragErasing) {
        recomputeMaskBounds();
    }
    emit maskChanged();
    emit overlayUpdated();
}

bool AiRestoreTool::onKeyPress(const ToolContext& /*ctx*/, QKeyEvent* event)
{
    if (!event) {
        return false;
    }

    if (event->key() == Qt::Key_Escape) {
        if (m_busy) {
            emit cancelRequested();
            return true;
        }
        if (hasMask()) {
            clearMask();
            return true;
        }
        return false;
    }

    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !m_busy && hasMask()) {
        emit executeRequested();
        return true;
    }

    if (event->key() == Qt::Key_BracketLeft) {
        setDiameter(stepAiBrushDiameter(m_diameter, false));
        return true;
    }
    if (event->key() == Qt::Key_BracketRight) {
        setDiameter(stepAiBrushDiameter(m_diameter, true));
        return true;
    }
    return false;
}

void AiRestoreTool::paintOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (!ctx.document || !ctx.viewportTransform) {
        return;
    }

    const ViewportTransform* vt = ctx.viewportTransform;
    const double zoom = vt->zoom();

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    // 1. 渲染用户手动涂抹的 AI 修复区域蒙版（半透明绯红覆盖层，60FPS 零底图重合成）
    if (m_maskDevice && !m_maskBounds.isEmpty()) {
        const QRect vpRect = painter.viewport();
        const QPointF cTopLeft = vt->screenToCanvas(QPointF(vpRect.left(), vpRect.top()));
        const QPointF cBotRight = vt->screenToCanvas(QPointF(vpRect.right() + 1, vpRect.bottom() + 1));
        const QRect visibleCanvas(
            static_cast<int>(std::floor(cTopLeft.x())) - 1,
            static_cast<int>(std::floor(cTopLeft.y())) - 1,
            static_cast<int>(std::ceil(cBotRight.x() - cTopLeft.x())) + 3,
            static_cast<int>(std::ceil(cBotRight.y() - cTopLeft.y())) + 3);

        const QRect drawRect = m_maskBounds
            .intersected(visibleCanvas)
            .intersected(QRect(QPoint(0, 0), ctx.document->canvasSize()));

        if (!drawRect.isEmpty()) {
            const int rw = drawRect.width();
            const int rh = drawRect.height();
            const int maxSide = std::max(rw, rh);
            const int step = (maxSide > 1024) ? ((maxSide + 1023) / 1024) : 1;
            const int outW = std::max(1, (rw + step - 1) / step);
            const int outH = std::max(1, (rh + step - 1) / step);

            QImage previewImg(outW, outH, QImage::Format_ARGB32_Premultiplied);
            previewImg.fill(0);

            auto encodeOverlayPixel = [](std::uint32_t m) -> std::uint32_t {
                const std::uint32_t a = (m * 145U + 127U) / 255U;
                const std::uint32_t r = (a * 226U + 127U) / 255U;
                const std::uint32_t g = (a * 62U + 127U) / 255U;
                const std::uint32_t b = (a * 102U + 127U) / 255U;
                return (a << 24U) | (r << 16U) | (g << 8U) | b;
            };

            if (step == 1) {
                std::vector<std::uint8_t> alphaBuf(static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh), 0);
                m_maskDevice->readRect(drawRect, alphaBuf.data(), rw);
                for (int y = 0; y < rh; ++y) {
                    auto* dstLine = reinterpret_cast<std::uint32_t*>(previewImg.scanLine(y));
                    const std::uint8_t* srcLine = alphaBuf.data() + static_cast<std::size_t>(y) * rw;
                    for (int x = 0; x < rw; ++x) {
                        if (srcLine[x] > 0) {
                            dstLine[x] = encodeOverlayPixel(srcLine[x]);
                        }
                    }
                }
            } else {
                for (int oy = 0; oy < outH; ++oy) {
                    const int cy = std::min(drawRect.top() + oy * step, drawRect.bottom());
                    auto* dstLine = reinterpret_cast<std::uint32_t*>(previewImg.scanLine(oy));
                    for (int ox = 0; ox < outW; ++ox) {
                        const int cx = std::min(drawRect.left() + ox * step, drawRect.right());
                        const core::TileCoord tc = core::PaintDevice::pixelToTile(cx, cy);
                        auto tile = m_maskDevice->tileForRead(tc);
                        if (!tile) {
                            continue;
                        }
                        const int lx = cx - tc.x * core::kTileSize;
                        const int ly = cy - tc.y * core::kTileSize;
                        const std::uint32_t m = tile->data()[static_cast<std::size_t>(ly) * core::kTileSize + lx];
                        if (m > 0U) {
                            dstLine[ox] = encodeOverlayPixel(m);
                        }
                    }
                }
            }

            const QPointF sTL = vt->canvasToScreen(QPointF(drawRect.left(), drawRect.top()));
            const QPointF sBR = vt->canvasToScreen(QPointF(drawRect.right() + 1, drawRect.bottom() + 1));
            painter.setRenderHint(QPainter::SmoothPixmapTransform, zoom < 2.0);
            painter.drawImage(QRectF(sTL, sBR), previewImg);
        }

        // 绘制自动扩边后的 AI 上下文发送范围虚线框，直观反馈完整细节截取视野
        const QRect expandedRoi = computeExpandedContextRoi(m_maskBounds, ctx.document->canvasSize());
        if (!expandedRoi.isEmpty() && expandedRoi != m_maskBounds) {
            const QPointF eTL = vt->canvasToScreen(QPointF(expandedRoi.left(), expandedRoi.top()));
            const QPointF eBR = vt->canvasToScreen(QPointF(expandedRoi.right() + 1, expandedRoi.bottom() + 1));
            QPen ctxPen(QColor(110, 195, 255, 175), 1.0, Qt::DashLine);
            painter.setPen(ctxPen);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(QRectF(eTL, eBR));
        }
    }

    // 2. 绘制画笔光标（涂抹：绯红白双环；擦除/按住 Alt：青白双环）
    if (m_hasHover && !m_busy) {
        const QPointF sPos = vt->canvasToScreen(m_hoverCanvasPos);
        const double sRadius = std::max(3.0, static_cast<double>(m_diameter) * 0.5 * zoom);
        const bool erasingNow = m_eraseMode || ((QGuiApplication::keyboardModifiers() & Qt::AltModifier) != 0);

        painter.setPen(QPen(QColor(0, 0, 0, 200), 2.2));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(sPos, sRadius, sRadius);

        painter.setPen(QPen(erasingNow ? QColor(0x52, 0xC4, 0xFF) : QColor(0xFF, 0x8A, 0xA6), 1.3));
        painter.drawEllipse(sPos, sRadius, sRadius);
    }

    // 3. 顶部状态提示胶囊（推理进行中显示蓝框进度提示，异常提示显示琥珀胶囊）
    const QString banner = m_busy ? m_busyStatusText : m_statusHint;
    if (!banner.isEmpty()) {
        QFont font = painter.font();
        font.setPointSize(9);
        painter.setFont(font);
        const QFontMetrics fm(font);
        const QRect tr = fm.boundingRect(banner);
        const QRectF badge(12.0, 12.0, tr.width() + 22.0, tr.height() + 10.0);
        painter.setPen(QPen(m_busy ? QColor(0x52, 0x94, 0xE2) : QColor(0xE0, 0x90, 0x40), 1.0));
        painter.setBrush(m_busy ? QColor(20, 30, 44, 232) : QColor(28, 24, 20, 224));
        painter.drawRoundedRect(badge, 4.0, 4.0);
        painter.setPen(m_busy ? QColor(215, 235, 255) : QColor(245, 225, 200));
        painter.drawText(badge, Qt::AlignCenter, banner);
    }

    painter.restore();
}

} // namespace yh::editor
