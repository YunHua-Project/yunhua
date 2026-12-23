#include "editor_kit/tools/HdRestoreTool.h"

#include "document/Document.h"
#include "document/DocumentProjection.h"
#include "editor_kit/canvas/ViewportTransform.h"

#include <QFont>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yh::editor {

namespace {

QBrush createDarkCheckerBrush()
{
    static QBrush s_brush = []() {
        QPixmap tile(16, 16);
        tile.fill(QColor(0x36, 0x36, 0x36));
        QPainter p(&tile);
        p.fillRect(0, 0, 8, 8, QColor(0x2B, 0x2B, 0x2B));
        p.fillRect(8, 8, 8, 8, QColor(0x2B, 0x2B, 0x2B));
        return QBrush(tile);
    }();
    return s_brush;
}

} // namespace

HdRestoreTool::HdRestoreTool(QObject* parent)
    : QObject(parent)
{
}

QCursor HdRestoreTool::hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (m_busy) {
        return Qt::WaitCursor;
    }
    if (m_interactionMode == HdRestoreInteractionMode::EraseResult && hasResultLayer()) {
        return Qt::BlankCursor;
    }
    if (m_curtainEnabled && !m_comparingOriginal && hasResultLayer()) {
        if (m_draggingCurtain || hitTestCurtainHandle(ctx, canvasPos)) {
            return Qt::SplitHCursor;
        }
    }
    return Qt::ArrowCursor;
}

void HdRestoreTool::onActivate(const ToolContext& /*ctx*/)
{
    emit overlayUpdated();
}

void HdRestoreTool::onDeactivate(const ToolContext& ctx)
{
    m_draggingCurtain = false;
    if (m_draggingErase && m_eraseSession.has_value() && ctx.document) {
        ctx.document->commitPaintStroke(*m_eraseSession, QStringLiteral("高清修复局部擦回原画"));
    }
    m_draggingErase = false;
    m_eraseSession.reset();
    m_hasHover = false;
    if (m_comparingOriginal) {
        setComparingOriginal(false);
    }
    emit overlayUpdated();
}

void HdRestoreTool::setHdMode(ai::HdRestoreMode mode)
{
    if (m_hdMode == mode) {
        return;
    }
    m_hdMode = mode;
    emit parametersChanged();
}

void HdRestoreTool::setScope(ai::HdRestoreScope scope)
{
    if (m_scope == scope) {
        return;
    }
    m_scope = scope;
    emit parametersChanged();
    emit overlayUpdated();
}

void HdRestoreTool::setResolutionPreset(ai::HdRestoreResolutionPreset preset)
{
    if (m_resolutionPreset == preset) {
        return;
    }
    m_resolutionPreset = preset;
    emit parametersChanged();
}

void HdRestoreTool::setUpscaleCanvasWhenHigher(bool enabled)
{
    if (m_upscaleCanvasWhenHigher == enabled) {
        return;
    }
    m_upscaleCanvasWhenHigher = enabled;
    emit parametersChanged();
}

void HdRestoreTool::setUseVlAnalyze(bool enabled)
{
    if (m_useVlAnalyze == enabled) {
        return;
    }
    m_useVlAnalyze = enabled;
    emit parametersChanged();
}

void HdRestoreTool::setPreserveTone(bool enabled)
{
    if (m_preserveTone == enabled) {
        return;
    }
    m_preserveTone = enabled;
    emit parametersChanged();
}

void HdRestoreTool::setStrength(int percent)
{
    const int clamped = std::clamp(percent, 0, 100);
    if (m_strength == clamped) {
        return;
    }
    m_strength = clamped;
    emit parametersChanged();
}

void HdRestoreTool::setCustomPrompt(const QString& prompt)
{
    if (m_customPrompt == prompt) {
        return;
    }
    m_customPrompt = prompt;
    emit parametersChanged();
}

void HdRestoreTool::setInteractionMode(HdRestoreInteractionMode mode)
{
    if (m_interactionMode == mode) {
        return;
    }
    m_interactionMode = mode;
    m_draggingCurtain = false;
    m_draggingErase = false;
    m_eraseSession.reset();
    emit parametersChanged();
    emit overlayUpdated();
}

void HdRestoreTool::setEraseBrushDiameter(int px)
{
    const int clamped = std::clamp(px, 6, 300);
    if (m_eraseBrushDiameter == clamped) {
        return;
    }
    m_eraseBrushDiameter = clamped;
    m_eraseBrushDirty = true;
    emit parametersChanged();
    emit overlayUpdated();
}

void HdRestoreTool::setResultLayerId(const QUuid& layerId)
{
    if (m_resultLayerId == layerId) {
        return;
    }
    m_resultLayerId = layerId;
    m_beforeCache = {};
    if (m_resultLayerId.isNull()) {
        m_curtainEnabled = false;
        if (m_interactionMode == HdRestoreInteractionMode::EraseResult) {
            m_interactionMode = HdRestoreInteractionMode::Review;
        }
        if (m_comparingOriginal) {
            setComparingOriginal(false);
        }
    }
    emit parametersChanged();
    emit overlayUpdated();
}

void HdRestoreTool::setCurtainEnabled(bool enabled)
{
    const bool next = enabled && hasResultLayer();
    if (m_curtainEnabled == next) {
        return;
    }
    m_curtainEnabled = next;
    m_draggingCurtain = false;
    emit parametersChanged();
    emit overlayUpdated();
}

void HdRestoreTool::setCurtainRatio(double ratio)
{
    const double clamped = std::clamp(ratio, 0.02, 0.98);
    if (std::fabs(m_curtainRatio - clamped) < 1e-4) {
        return;
    }
    m_curtainRatio = clamped;
    emit overlayUpdated();
}

void HdRestoreTool::setComparingOriginal(bool active)
{
    const bool next = active && hasResultLayer();
    if (m_comparingOriginal == next) {
        return;
    }
    m_comparingOriginal = next;
    emit compareOriginalChanged(next);
    emit overlayUpdated();
}

void HdRestoreTool::setBusyState(bool busy, const QString& statusText)
{
    m_busy = busy;
    m_busyStatusText = statusText;
    if (busy) {
        m_draggingCurtain = false;
        m_draggingErase = false;
        m_eraseSession.reset();
    }
    emit overlayUpdated();
}

void HdRestoreTool::ensureEraseBrushCache()
{
    if (!m_eraseBrushDirty && m_eraseBrushCache.size == m_eraseBrushDiameter) {
        return;
    }
    m_eraseBrushCache = algo::buildRadialBrushMask(m_eraseBrushDiameter, 0.50f);
    m_eraseBrushDirty = false;
}

QRectF HdRestoreTool::visibleCanvasScreenRect(const ToolContext& ctx) const
{
    if (!ctx.viewportTransform) {
        return {};
    }
    const QRectF canvasScreen = ctx.viewportTransform->canvasRectInScreen();
    const QSize vpSize = ctx.viewportTransform->viewportSize();
    if (!vpSize.isValid() || vpSize.isEmpty()) {
        return canvasScreen;
    }
    return canvasScreen.intersected(QRectF(0.0, 0.0, static_cast<double>(vpSize.width()), static_cast<double>(vpSize.height())));
}

bool HdRestoreTool::hitTestCurtainHandle(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (!ctx.viewportTransform || !m_curtainEnabled || m_comparingOriginal || !hasResultLayer()) {
        return false;
    }
    const QRectF vis = visibleCanvasScreenRect(ctx);
    if (!vis.isValid() || vis.isEmpty()) {
        return false;
    }
    const QPointF sp = ctx.viewportTransform->canvasToScreen(canvasPos);
    if (!vis.adjusted(-16.0, -4.0, 16.0, 4.0).contains(sp)) {
        return false;
    }
    const double splitX = vis.left() + m_curtainRatio * vis.width();
    return std::fabs(sp.x() - splitX) <= 18.0;
}

void HdRestoreTool::updateCurtainFromCanvasPos(const ToolContext& ctx, const QPointF& canvasPos)
{
    if (!ctx.viewportTransform) {
        return;
    }
    const QRectF vis = visibleCanvasScreenRect(ctx);
    if (!vis.isValid() || vis.width() <= 1.0) {
        return;
    }
    const QPointF sp = ctx.viewportTransform->canvasToScreen(canvasPos);
    const double ratio = (sp.x() - vis.left()) / vis.width();
    setCurtainRatio(ratio);
}

void HdRestoreTool::applyEraseResultLine(const ToolContext& ctx, const QPointF& fromCanvas, const QPointF& toCanvas)
{
    if (!ctx.document || !m_eraseSession.has_value()) {
        return;
    }
    ensureEraseBrushCache();
    const double dx = toCanvas.x() - fromCanvas.x();
    const double dy = toCanvas.y() - fromCanvas.y();
    const double dist = std::hypot(dx, dy);
    const double step = std::max(1.5, static_cast<double>(m_eraseBrushDiameter) * 0.22);
    if (dist < 1e-4) {
        return;
    }

    double traveled = step - m_eraseDistRem;
    while (traveled <= dist) {
        const double t = traveled / dist;
        ctx.document->applyEraseDab(
            *m_eraseSession,
            QPointF(fromCanvas.x() + dx * t, fromCanvas.y() + dy * t),
            m_eraseBrushCache,
            1.0f);
        traveled += step;
    }
    m_eraseDistRem = dist - (traveled - step);
}

void HdRestoreTool::onPointerPress(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    if (m_busy || !ctx.document) {
        return;
    }
    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (btn != Qt::LeftButton) {
        return;
    }

    if (m_interactionMode == HdRestoreInteractionMode::EraseResult && hasResultLayer()) {
        auto sess = ctx.document->beginPaintStrokeForLayer(m_resultLayerId);
        if (!sess.has_value()) {
            return;
        }
        m_eraseSession = std::move(sess);
        m_draggingErase = true;
        m_lastErasePos = canvasPos;
        m_eraseDistRem = 0.0;
        ensureEraseBrushCache();
        ctx.document->applyEraseDab(*m_eraseSession, canvasPos, m_eraseBrushCache, 1.0f);
        emit overlayUpdated();
        return;
    }

    if (m_curtainEnabled && !m_comparingOriginal && hasResultLayer()) {
        m_draggingCurtain = true;
        updateCurtainFromCanvasPos(ctx, canvasPos);
    }
}

void HdRestoreTool::onPointerMove(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButtons btns,
    Qt::KeyboardModifiers /*mods*/)
{
    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (m_busy) {
        return;
    }

    if (m_draggingErase && (btns & Qt::LeftButton) && m_eraseSession.has_value()) {
        applyEraseResultLine(ctx, m_lastErasePos, canvasPos);
        m_lastErasePos = canvasPos;
        emit overlayUpdated();
        return;
    }

    if (m_draggingCurtain && (btns & Qt::LeftButton)) {
        updateCurtainFromCanvasPos(ctx, canvasPos);
        return;
    }

    if (m_interactionMode == HdRestoreInteractionMode::EraseResult && hasResultLayer()) {
        emit overlayUpdated();
    }
}

void HdRestoreTool::onPointerRelease(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (btn != Qt::LeftButton) {
        return;
    }

    if (m_draggingErase) {
        if (m_eraseSession.has_value() && ctx.document) {
            ctx.document->commitPaintStroke(*m_eraseSession, QStringLiteral("高清修复局部擦回原画"));
        }
        m_eraseSession.reset();
        m_draggingErase = false;
        emit overlayUpdated();
        return;
    }

    if (m_draggingCurtain) {
        m_draggingCurtain = false;
        emit overlayUpdated();
    }
}

bool HdRestoreTool::onKeyPress(const ToolContext& /*ctx*/, QKeyEvent* event)
{
    if (!event) {
        return false;
    }
    const int key = event->key();
    if (key == Qt::Key_Backslash) {
        if (!event->isAutoRepeat() && hasResultLayer()) {
            setComparingOriginal(true);
        }
        return true;
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        if (!m_busy) {
            emit executeRequested();
        }
        return true;
    }
    if (key == Qt::Key_Escape) {
        if (m_busy) {
            emit cancelRequested();
        } else if (m_curtainEnabled) {
            setCurtainEnabled(false);
        }
        return true;
    }
    if (key == Qt::Key_BracketLeft) {
        setEraseBrushDiameter(std::max(6, m_eraseBrushDiameter - (m_eraseBrushDiameter > 40 ? 8 : 4)));
        return true;
    }
    if (key == Qt::Key_BracketRight) {
        setEraseBrushDiameter(std::min(300, m_eraseBrushDiameter + (m_eraseBrushDiameter >= 40 ? 8 : 4)));
        return true;
    }
    return false;
}

bool HdRestoreTool::onKeyRelease(const ToolContext& /*ctx*/, QKeyEvent* event)
{
    if (!event) {
        return false;
    }
    if (event->key() == Qt::Key_Backslash && !event->isAutoRepeat()) {
        if (m_comparingOriginal) {
            setComparingOriginal(false);
        }
        return true;
    }
    return false;
}

void HdRestoreTool::paintOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (!ctx.document || !ctx.viewportTransform) {
        return;
    }

    const QRectF canvasScreen = ctx.viewportTransform->canvasRectInScreen();
    if (!canvasScreen.isValid() || canvasScreen.isEmpty()) {
        return;
    }

    painter.save();

    // 1. 60 FPS 分屏卷帘对比（左侧绘制排除高清层后的原画，右侧透出实时高清修复结果）
    if (m_curtainEnabled && !m_comparingOriginal && hasResultLayer()) {
        const auto resultNode = ctx.document->findNode(m_resultLayerId);
        if (resultNode && resultNode->isVisible()) {
            const QRectF visScreen = visibleCanvasScreenRect(ctx);
            if (visScreen.isValid() && !visScreen.isEmpty() && canvasScreen.width() > 0.0 && canvasScreen.height() > 0.0) {
                const QSize canvasSize = ctx.document->canvasSize();
                const double u0 = (visScreen.left() - canvasScreen.left()) / canvasScreen.width();
                const double v0 = (visScreen.top() - canvasScreen.top()) / canvasScreen.height();
                const double u1 = (visScreen.right() - canvasScreen.left()) / canvasScreen.width();
                const double v1 = (visScreen.bottom() - canvasScreen.top()) / canvasScreen.height();

                const int cLeft = std::clamp(static_cast<int>(std::floor(u0 * canvasSize.width())), 0, canvasSize.width() - 1);
                const int cTop = std::clamp(static_cast<int>(std::floor(v0 * canvasSize.height())), 0, canvasSize.height() - 1);
                const int cRight = std::clamp(static_cast<int>(std::ceil(u1 * canvasSize.width())) - 1, cLeft, canvasSize.width() - 1);
                const int cBottom = std::clamp(static_cast<int>(std::ceil(v1 * canvasSize.height())) - 1, cTop, canvasSize.height() - 1);
                const QRect visCanvasRect(QPoint(cLeft, cTop), QPoint(cRight, cBottom));

                const double displayScale = ctx.viewportTransform->zoom();
                const std::size_t desiredMip = doc::DocumentProjection::chooseMipLevel(canvasSize, displayScale);
                const bool cacheHit = !m_beforeCache.image.isNull()
                    && m_beforeCache.visualRevision == ctx.document->visualRevision()
                    && m_beforeCache.excludeLayerId == m_resultLayerId
                    && m_beforeCache.visibleCanvasRect == visCanvasRect
                    && m_beforeCache.mipLevel == desiredMip;

                if (!cacheHit) {
                    const doc::CompositeBuffer buf = ctx.document->projection()->compositeViewportRegion(
                        *ctx.document, displayScale, visCanvasRect, m_resultLayerId);
                    m_beforeCache = {};
                    m_beforeCache.visualRevision = ctx.document->visualRevision();
                    m_beforeCache.excludeLayerId = m_resultLayerId;
                    m_beforeCache.visibleCanvasRect = visCanvasRect;
                    m_beforeCache.mipLevel = desiredMip;
                    if (!buf.isEmpty()) {
                        QImage img(buf.width(), buf.height(), QImage::Format_RGBA8888_Premultiplied);
                        for (int y = 0; y < buf.height(); ++y) {
                            std::memcpy(
                                img.scanLine(y),
                                buf.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(buf.bytesPerLine()),
                                static_cast<std::size_t>(buf.bytesPerLine()));
                        }
                        m_beforeCache.levelRect = buf.levelRect;
                        m_beforeCache.levelFullSize = buf.levelFullSize;
                        m_beforeCache.scale = buf.scale;
                        m_beforeCache.image = std::move(img);
                    }
                }

                const double splitX = visScreen.left() + m_curtainRatio * visScreen.width();
                const QRectF leftClip(visScreen.left(), visScreen.top(), std::max(0.0, splitX - visScreen.left()), visScreen.height());

                if (leftClip.width() > 0.5) {
                    painter.save();
                    painter.setClipRect(leftClip);
                    painter.setBrushOrigin(canvasScreen.topLeft().toPoint());
                    painter.fillRect(leftClip, createDarkCheckerBrush());

                    if (!m_beforeCache.image.isNull()
                        && m_beforeCache.levelFullSize.width() > 0
                        && m_beforeCache.levelFullSize.height() > 0) {
                        const double lu0 = static_cast<double>(m_beforeCache.levelRect.left()) / m_beforeCache.levelFullSize.width();
                        const double lv0 = static_cast<double>(m_beforeCache.levelRect.top()) / m_beforeCache.levelFullSize.height();
                        const double lu1 = static_cast<double>(m_beforeCache.levelRect.right() + 1) / m_beforeCache.levelFullSize.width();
                        const double lv1 = static_cast<double>(m_beforeCache.levelRect.bottom() + 1) / m_beforeCache.levelFullSize.height();
                        const QRectF dstRect(
                            canvasScreen.left() + lu0 * canvasScreen.width(),
                            canvasScreen.top() + lv0 * canvasScreen.height(),
                            (lu1 - lu0) * canvasScreen.width(),
                            (lv1 - lv0) * canvasScreen.height());
                        painter.setRenderHint(QPainter::SmoothPixmapTransform, displayScale < 2.0);
                        painter.drawImage(dstRect, m_beforeCache.image);
                    }
                    painter.restore();
                }

                // 绘制分屏竖线、拖拽圆钮与顶部「修复前 / 高清修复后」浮标
                painter.save();
                painter.setRenderHint(QPainter::Antialiasing, true);

                painter.setPen(QPen(QColor(0, 0, 0, 170), 3.2));
                painter.drawLine(QPointF(splitX, visScreen.top()), QPointF(splitX, visScreen.bottom()));
                painter.setPen(QPen(QColor(255, 255, 255, 240), 1.5));
                painter.drawLine(QPointF(splitX, visScreen.top()), QPointF(splitX, visScreen.bottom()));

                // 中央拖拽圆钮（左右双箭头）
                const QPointF handleCenter(splitX, visScreen.center().y());
                constexpr double kHandleR = 14.0;
                painter.setPen(QPen(QColor(255, 255, 255, 235), 1.6));
                painter.setBrush(QColor(28, 32, 38, 220));
                painter.drawEllipse(handleCenter, kHandleR, kHandleR);

                painter.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                // 左箭头 <
                painter.drawLine(QPointF(handleCenter.x() - 3.5, handleCenter.y() - 4.0), QPointF(handleCenter.x() - 7.5, handleCenter.y()));
                painter.drawLine(QPointF(handleCenter.x() - 7.5, handleCenter.y()), QPointF(handleCenter.x() - 3.5, handleCenter.y() + 4.0));
                // 右箭头 >
                painter.drawLine(QPointF(handleCenter.x() + 3.5, handleCenter.y() - 4.0), QPointF(handleCenter.x() + 7.5, handleCenter.y()));
                painter.drawLine(QPointF(handleCenter.x() + 7.5, handleCenter.y()), QPointF(handleCenter.x() + 3.5, handleCenter.y() + 4.0));

                // 顶部左右对比标签胶囊
                auto drawPill = [&](const QString& text, const QRectF& rect, const QColor& bg) {
                    if (rect.width() <= 10.0) {
                        return;
                    }
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(bg);
                    painter.drawRoundedRect(rect, 4.0, 4.0);
                    QFont f = painter.font();
                    f.setPointSize(9);
                    f.setBold(true);
                    painter.setFont(f);
                    painter.setPen(QColor(245, 245, 245));
                    painter.drawText(rect, Qt::AlignCenter, text);
                };

                const double pillY = visScreen.top() + 10.0;
                if (splitX - visScreen.left() > 74.0) {
                    drawPill(
                        QStringLiteral("修复前"),
                        QRectF(splitX - 66.0, pillY, 56.0, 22.0),
                        QColor(24, 24, 24, 190));
                }
                if (visScreen.right() - splitX > 92.0) {
                    drawPill(
                        QStringLiteral("高清修复后"),
                        QRectF(splitX + 10.0, pillY, 76.0, 22.0),
                        QColor(38, 108, 182, 210));
                }
                painter.restore();
            }
        }
    }

    // 2. 柔边「擦回原画」笔刷光标圆环
    if (m_hasHover && !m_busy && m_interactionMode == HdRestoreInteractionMode::EraseResult && hasResultLayer()) {
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QPointF sp = ctx.viewportTransform->canvasToScreen(m_hoverCanvasPos);
        const double r = std::max(3.0, (static_cast<double>(m_eraseBrushDiameter) * 0.5) * ctx.viewportTransform->zoom());
        painter.setPen(QPen(QColor(0, 0, 0, 175), 2.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(sp, r, r);
        painter.setPen(QPen(QColor(248, 180, 72), 1.3));
        painter.drawEllipse(sp, r, r);
    }

    painter.restore();
}

} // namespace yh::editor
