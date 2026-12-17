#include "editor_kit/tools/CloneStampTool.h"

#include "editor_kit/canvas/ViewportTransform.h"

#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace yh::editor {

namespace {

int stepBrushDiameter(int current, bool increase) noexcept
{
    if (increase) {
        if (current < 10) return current + 1;
        if (current < 50) return std::min(500, current + 5);
        if (current < 100) return std::min(500, current + 10);
        return std::min(500, current + 25);
    }
    if (current <= 10) return std::max(1, current - 1);
    if (current <= 50) return std::max(1, current - 5);
    if (current <= 100) return std::max(1, current - 10);
    return std::max(1, current - 25);
}

} // namespace

CloneStampTool::CloneStampTool(QObject* parent)
    : QObject(parent)
{
}

CloneStampTool::~CloneStampTool()
{
    cancelStrokeIfActive(m_strokeDoc);
}

QCursor CloneStampTool::hoverCursor(const ToolContext& /*ctx*/, const QPointF& /*canvasPos*/) const
{
    // 笔刷圆环已由 paintOverlay 精准绘制，保留细十字辅助中心定位
    return Qt::CrossCursor;
}

void CloneStampTool::onActivate(const ToolContext& /*ctx*/)
{
    m_statusHint.clear();
    emit overlayUpdated();
}

void CloneStampTool::onDeactivate(const ToolContext& ctx)
{
    cancelStrokeIfActive(ctx.document ? ctx.document : m_strokeDoc);
    m_hasHover = false;
    m_statusHint.clear();
    emit overlayUpdated();
}

void CloneStampTool::setDiameter(int px)
{
    const int clamped = std::clamp(px, 1, 500);
    if (m_diameter == clamped) {
        return;
    }
    m_diameter = clamped;
    m_brushMaskDirty = true;
    emit parametersChanged();
    emit overlayUpdated();
}

void CloneStampTool::setHardness(int percent)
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

void CloneStampTool::setOpacity(int percent)
{
    const int clamped = std::clamp(percent, 1, 100);
    if (m_opacity == clamped) {
        return;
    }
    m_opacity = clamped;
    emit parametersChanged();
}

void CloneStampTool::setFlow(int percent)
{
    const int clamped = std::clamp(percent, 1, 100);
    if (m_flow == clamped) {
        return;
    }
    m_flow = clamped;
    emit parametersChanged();
}

void CloneStampTool::setSpacing(int percent)
{
    const int clamped = std::clamp(percent, 1, 100);
    if (m_spacing == clamped) {
        return;
    }
    m_spacing = clamped;
    emit parametersChanged();
}

void CloneStampTool::setAligned(bool enabled)
{
    if (m_aligned == enabled) {
        return;
    }
    m_aligned = enabled;
    if (!m_aligned) {
        m_hasLockedOffset = false;
    }
    emit parametersChanged();
    emit overlayUpdated();
}

void CloneStampTool::setShowSourceOverlay(bool enabled)
{
    if (m_showSourceOverlay == enabled) {
        return;
    }
    m_showSourceOverlay = enabled;
    emit parametersChanged();
    emit overlayUpdated();
}

void CloneStampTool::setSourcePoint(const QPointF& canvasPos)
{
    m_hasSource = true;
    m_sourceOrigin = canvasPos;
    m_hasLockedOffset = false;
    m_activeOffset = QPointF(0.0, 0.0);
    m_statusHint.clear();
    emit overlayUpdated();
}

void CloneStampTool::clearSource()
{
    m_hasSource = false;
    m_hasLockedOffset = false;
    m_activeOffset = QPointF(0.0, 0.0);
    m_hasLastPaintEnd = false;
    emit overlayUpdated();
}

void CloneStampTool::ensureBrushMaskCache()
{
    if (m_brushMaskDirty || m_brushMaskCache.size != m_diameter) {
        m_brushMaskCache = algo::buildRadialBrushMask(m_diameter, static_cast<float>(m_hardness) / 100.0f);
        m_brushMaskDirty = false;
    }
}

void CloneStampTool::cancelStrokeIfActive(doc::Document* doc)
{
    if (!m_painting) {
        return;
    }
    if (doc && m_strokeSession.has_value()) {
        doc->cancelPaintStroke(*m_strokeSession);
    }
    m_strokeSession.reset();
    m_strokeDoc = nullptr;
    m_painting = false;
}

void CloneStampTool::stampDabAt(const ToolContext& ctx, const QPointF& dstCanvasPos)
{
    if (!ctx.document || !m_strokeSession.has_value()) {
        return;
    }
    ensureBrushMaskCache();
    ctx.document->applyCloneDab(
        *m_strokeSession,
        dstCanvasPos,
        m_activeOffset,
        m_brushMaskCache,
        static_cast<float>(m_flow) / 100.0f,
        static_cast<float>(m_opacity) / 100.0f,
        m_blendMode,
        m_sampleScope);
}

void CloneStampTool::stampLineSegment(
    const ToolContext& ctx,
    const QPointF& fromCanvasPos,
    const QPointF& toCanvasPos)
{
    const double dx = toCanvasPos.x() - fromCanvasPos.x();
    const double dy = toCanvasPos.y() - fromCanvasPos.y();
    const double segLen = std::hypot(dx, dy);
    if (segLen < 1e-4) {
        return;
    }

    const double stepPx = std::max(1.0, static_cast<double>(m_diameter) * static_cast<double>(m_spacing) / 100.0);
    double d = stepPx - m_distanceRemainder;
    while (d <= segLen) {
        const double t = d / segLen;
        const QPointF pos(fromCanvasPos.x() + dx * t, fromCanvasPos.y() + dy * t);
        stampDabAt(ctx, pos);
        d += stepPx;
    }
    m_distanceRemainder = segLen - (d - stepPx);
}

void CloneStampTool::onPointerPress(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers mods)
{
    if (!ctx.document) {
        return;
    }

    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (btn == Qt::RightButton) {
        if (m_painting) {
            cancelStrokeIfActive(ctx.document);
            emit overlayUpdated();
        }
        return;
    }
    if (btn != Qt::LeftButton) {
        return;
    }

    // 1. Alt + 左键单击：定义仿制取样源（与 PS 完全一致）
    if ((mods & Qt::AltModifier) != 0) {
        if (m_painting) {
            cancelStrokeIfActive(ctx.document);
        }
        setSourcePoint(canvasPos);
        return;
    }

    // 2. 尚未定义取样源：在画布顶部给出友好提示，不弹阻塞模态框
    if (!m_hasSource) {
        m_statusHint = QStringLiteral("请先按住 Alt + 左键单击画布定义仿制取样源");
        emit overlayUpdated();
        return;
    }

    // 3. 校验当前活动图层可编辑（非锁定栅格层，支持空白新建层非破坏性修复）
    if (!ctx.document->canPaintOnActiveLayer()) {
        m_statusHint = QStringLiteral("当前目标图层已锁定或非栅格图层，无法仿制绘制");
        emit overlayUpdated();
        return;
    }

    auto session = ctx.document->beginPaintStroke();
    if (!session.has_value()) {
        return;
    }

    m_statusHint.clear();
    m_strokeSession = std::move(session);
    m_strokeDoc = ctx.document;
    m_painting = true;
    m_distanceRemainder = 0.0;

    // 对齐模式：首笔锁定偏移向量后跨笔触保持；非对齐模式：每笔均从原始取样源重新起笔
    if (!m_aligned || !m_hasLockedOffset) {
        m_activeOffset = m_sourceOrigin - canvasPos;
        m_hasLockedOffset = true;
    }

    // Shift + 点击：从上一笔终点沿直线均匀仿制至当前点击点（经典 PS 快捷操作）
    if ((mods & Qt::ShiftModifier) != 0 && m_hasLastPaintEnd) {
        stampLineSegment(ctx, m_lastPaintEnd, canvasPos);
    } else {
        stampDabAt(ctx, canvasPos);
    }

    m_lastDabPos = canvasPos;
    emit overlayUpdated();
}

void CloneStampTool::onPointerMove(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButtons btns,
    Qt::KeyboardModifiers /*mods*/)
{
    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (m_painting && (btns & Qt::LeftButton)) {
        stampLineSegment(ctx, m_lastDabPos, canvasPos);
        m_lastDabPos = canvasPos;
    }

    emit overlayUpdated();
}

void CloneStampTool::onPointerRelease(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    if (btn != Qt::LeftButton || !m_painting) {
        return;
    }

    doc::Document* doc = ctx.document ? ctx.document : m_strokeDoc;
    auto session = std::move(m_strokeSession);
    m_strokeDoc = nullptr;
    m_painting = false;
    m_lastPaintEnd = canvasPos;
    m_hasLastPaintEnd = true;

    if (doc && session.has_value()) {
        doc->commitPaintStroke(*session, QStringLiteral("仿制图章"));
    }
    emit overlayUpdated();
}

bool CloneStampTool::onKeyPress(const ToolContext& ctx, QKeyEvent* event)
{
    if (!event) {
        return false;
    }

    if (event->key() == Qt::Key_Escape && m_painting) {
        cancelStrokeIfActive(ctx.document ? ctx.document : m_strokeDoc);
        emit overlayUpdated();
        return true;
    }

    const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
    if (event->key() == Qt::Key_BracketLeft || event->key() == Qt::Key_BraceLeft) {
        if (shift || event->key() == Qt::Key_BraceLeft) {
            setHardness(m_hardness - 25);
        } else {
            setDiameter(stepBrushDiameter(m_diameter, false));
        }
        return true;
    }
    if (event->key() == Qt::Key_BracketRight || event->key() == Qt::Key_BraceRight) {
        if (shift || event->key() == Qt::Key_BraceRight) {
            setHardness(m_hardness + 25);
        } else {
            setDiameter(stepBrushDiameter(m_diameter, true));
        }
        return true;
    }
    return false;
}

QPointF CloneStampTool::currentPreviewSourceCenter() const noexcept
{
    if (m_painting || (m_aligned && m_hasLockedOffset)) {
        return m_hoverCanvasPos + m_activeOffset;
    }
    return m_sourceOrigin;
}

void CloneStampTool::paintOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (!ctx.document || !ctx.viewportTransform) {
        return;
    }

    const ViewportTransform* vt = ctx.viewportTransform;
    const double zoom = vt->zoom();
    const bool altHeld = (QGuiApplication::keyboardModifiers() & Qt::AltModifier) != 0;

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    // 1. 若已定义取样源，在目标笔刷圈内渲染待克隆源纹理实时预览（PS "显示叠加"），并在取样点绘制联动十字
    if (m_hasSource) {
        const QPointF srcCenter = m_hasHover ? currentPreviewSourceCenter() : m_sourceOrigin;

        if (m_hasHover && m_showSourceOverlay && !m_painting && !altHeld) {
            const int size = m_diameter;
            const int sx0 = static_cast<int>(std::floor(srcCenter.x() - static_cast<double>(size) * 0.5 + 0.5));
            const int sy0 = static_cast<int>(std::floor(srcCenter.y() - static_cast<double>(size) * 0.5 + 0.5));
            const QRect srcRect(sx0, sy0, size, size);
            const doc::CompositeBuffer patch = ctx.document->projection()->compositeSampleRegion(
                *ctx.document,
                m_sampleScope,
                ctx.document->activeGroupId(),
                ctx.document->activeLayerId(),
                srcRect);
            if (!patch.isEmpty()) {
                const QImage patchImg(
                    patch.pixels.data(),
                    patch.width(),
                    patch.height(),
                    patch.bytesPerLine(),
                    QImage::Format_RGBA8888_Premultiplied);

                const QPointF sCenter = vt->canvasToScreen(m_hoverCanvasPos);
                const double sRadius = std::max(2.0, static_cast<double>(m_diameter) * 0.5 * zoom);
                const QRectF dstScreenRect(sCenter.x() - sRadius, sCenter.y() - sRadius, sRadius * 2.0, sRadius * 2.0);

                painter.save();
                QPainterPath clipCircle;
                clipCircle.addEllipse(sCenter, sRadius, sRadius);
                painter.setClipPath(clipCircle);
                painter.setOpacity(0.55 * static_cast<double>(m_opacity) / 100.0);
                painter.setRenderHint(QPainter::SmoothPixmapTransform, zoom < 2.0);
                painter.drawImage(dstScreenRect, patchImg);
                painter.restore();
            }
        }

        // 绘制源取样点联动 "+" 准星（绘画时实时跟随偏移移动）
        const QPointF sSrc = vt->canvasToScreen(srcCenter);
        painter.setPen(QPen(QColor(0, 0, 0, 210), 2.4));
        painter.drawLine(QPointF(sSrc.x() - 7.0, sSrc.y()), QPointF(sSrc.x() + 7.0, sSrc.y()));
        painter.drawLine(QPointF(sSrc.x(), sSrc.y() - 7.0), QPointF(sSrc.x(), sSrc.y() + 7.0));
        painter.setPen(QPen(QColor(250, 250, 250, 240), 1.2));
        painter.drawLine(QPointF(sSrc.x() - 7.0, sSrc.y()), QPointF(sSrc.x() + 7.0, sSrc.y()));
        painter.drawLine(QPointF(sSrc.x(), sSrc.y() - 7.0), QPointF(sSrc.x(), sSrc.y() + 7.0));
    }

    // 2. 绘制画笔圆环光标（按住 Alt 时切换为青白取样靶心准星）
    if (m_hasHover) {
        const QPointF sPos = vt->canvasToScreen(m_hoverCanvasPos);
        const double sRadius = std::max(2.5, static_cast<double>(m_diameter) * 0.5 * zoom);

        if (altHeld) {
            painter.setPen(QPen(QColor(0, 0, 0, 210), 2.4));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(sPos, 10.0, 10.0);
            painter.setPen(QPen(QColor(0x52, 0xC4, 0xFF), 1.5));
            painter.drawEllipse(sPos, 10.0, 10.0);
            painter.drawLine(QPointF(sPos.x() - 14.0, sPos.y()), QPointF(sPos.x() - 5.0, sPos.y()));
            painter.drawLine(QPointF(sPos.x() + 5.0, sPos.y()), QPointF(sPos.x() + 14.0, sPos.y()));
            painter.drawLine(QPointF(sPos.x(), sPos.y() - 14.0), QPointF(sPos.x(), sPos.y() - 5.0));
            painter.drawLine(QPointF(sPos.x(), sPos.y() + 5.0), QPointF(sPos.x(), sPos.y() + 14.0));
        } else {
            painter.setPen(QPen(QColor(0, 0, 0, 190), 2.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(sPos, sRadius, sRadius);

            painter.setPen(QPen(QColor(250, 250, 250, 235), 1.1));
            painter.drawEllipse(sPos, sRadius, sRadius);
        }
    }

    // 3. 顶部提示胶囊（未定义取样源或图层锁定时提示）
    if (!m_statusHint.isEmpty()) {
        QFont font = painter.font();
        font.setPointSize(9);
        painter.setFont(font);
        const QFontMetrics fm(font);
        const QRect tr = fm.boundingRect(m_statusHint);
        const QRectF badge(12.0, 12.0, tr.width() + 20.0, tr.height() + 10.0);
        painter.setPen(QPen(QColor(0xE0, 0x90, 0x40), 1.0));
        painter.setBrush(QColor(28, 24, 20, 220));
        painter.drawRoundedRect(badge, 4.0, 4.0);
        painter.setPen(QColor(245, 225, 200));
        painter.drawText(badge, Qt::AlignCenter, m_statusHint);
    }

    painter.restore();
}

} // namespace yh::editor
