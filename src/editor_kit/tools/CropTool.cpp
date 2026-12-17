#include "editor_kit/tools/CropTool.h"

#include "document/Document.h"
#include "editor_kit/canvas/ViewportTransform.h"

#include <QFontMetrics>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace yh::editor {

namespace {

constexpr double kHandleHitRadiusPx = 11.0;

QRect normalizedPositiveRect(int x0, int y0, int x1, int y1)
{
    const int left = std::min(x0, x1);
    const int top = std::min(y0, y1);
    const int right = std::max(x0, x1);
    const int bottom = std::max(y0, y1);
    return QRect(left, top, std::max(1, right - left), std::max(1, bottom - top));
}

} // namespace

CropTool::CropTool(QObject* parent)
    : QObject(parent)
{
}

void CropTool::onActivate(const ToolContext& ctx)
{
    m_lastContext = ctx;
    resetCrop(ctx);
}

void CropTool::onDeactivate(const ToolContext& /*ctx*/)
{
    m_activeHandle = DragHandle::None;
}

void CropTool::setCropRect(const QRect& rect)
{
    if (!rect.isValid() || rect.width() < 1 || rect.height() < 1) {
        return;
    }
    if (m_cropRect == rect) {
        return;
    }
    m_cropRect = rect;
    emit cropRectChanged(m_cropRect);
    emit overlayUpdated();
}

void CropTool::setAspectMode(CropAspectMode mode)
{
    if (m_aspectMode == mode) {
        return;
    }
    m_aspectMode = mode;
    applyAspectToCurrentRect(m_lastContext);
}

void CropTool::setShowRuleOfThirds(bool show)
{
    if (m_showRuleOfThirds == show) {
        return;
    }
    m_showRuleOfThirds = show;
    emit overlayUpdated();
}

double CropTool::targetAspectRatio(const ToolContext& ctx) const
{
    switch (m_aspectMode) {
    case CropAspectMode::Original:
        if (ctx.document && ctx.document->canvasSize().height() > 0) {
            return static_cast<double>(ctx.document->canvasSize().width())
                / static_cast<double>(ctx.document->canvasSize().height());
        }
        return 4.0 / 3.0;
    case CropAspectMode::Square1x1:
        return 1.0;
    case CropAspectMode::Ratio4x3:
        return 4.0 / 3.0;
    case CropAspectMode::Ratio3x2:
        return 3.0 / 2.0;
    case CropAspectMode::Ratio16x9:
        return 16.0 / 9.0;
    case CropAspectMode::Free:
    default:
        return 0.0;
    }
}

void CropTool::applyAspectToCurrentRect(const ToolContext& ctx)
{
    const double ratio = targetAspectRatio(ctx);
    if (ratio <= 0.0 || !m_cropRect.isValid()) {
        return;
    }

    const QPoint center = m_cropRect.center();
    int w = m_cropRect.width();
    int h = m_cropRect.height();
    if (static_cast<double>(w) / static_cast<double>(h) > ratio) {
        w = std::max(1, static_cast<int>(std::lround(static_cast<double>(h) * ratio)));
    } else {
        h = std::max(1, static_cast<int>(std::lround(static_cast<double>(w) / ratio)));
    }

    QRect next(center.x() - w / 2, center.y() - h / 2, w, h);
    setCropRect(next);
}

void CropTool::resetCrop(const ToolContext& ctx)
{
    m_lastContext = ctx;
    m_activeHandle = DragHandle::None;
    const QSize size = (ctx.document && ctx.document->canvasSize().isValid())
        ? ctx.document->canvasSize()
        : QSize(1600, 1200);
    m_cropRect = QRect(QPoint(0, 0), size);
    if (m_aspectMode != CropAspectMode::Free) {
        applyAspectToCurrentRect(ctx);
    } else {
        emit cropRectChanged(m_cropRect);
        emit overlayUpdated();
    }
}

bool CropTool::commitCrop(const ToolContext& ctx)
{
    m_lastContext = ctx;
    if (!ctx.document || !m_cropRect.isValid() || m_cropRect.width() < 1 || m_cropRect.height() < 1) {
        return false;
    }

    const QRect applied = m_cropRect;
    const bool ok = ctx.document->cropCanvas(applied, m_deleteCroppedPixels);
    m_cropRect = QRect(QPoint(0, 0), ctx.document->canvasSize());
    emit cropRectChanged(m_cropRect);
    emit overlayUpdated();
    if (ok) {
        emit cropCommitted(applied);
    }
    return ok;
}

CropTool::DragHandle CropTool::hitTestHandle(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (!ctx.viewportTransform) {
        return DragHandle::None;
    }
    const QPointF sp = ctx.viewportTransform->canvasToScreen(canvasPos);
    const QPointF tl = ctx.viewportTransform->canvasToScreen(QPointF(m_cropRect.left(), m_cropRect.top()));
    const QPointF br = ctx.viewportTransform->canvasToScreen(
        QPointF(m_cropRect.left() + m_cropRect.width(), m_cropRect.top() + m_cropRect.height()));
    const QRectF screenRect(tl, br);

    auto nearPt = [&](const QPointF& target) {
        return std::hypot(sp.x() - target.x(), sp.y() - target.y()) <= kHandleHitRadiusPx;
    };

    if (nearPt(screenRect.topLeft())) {
        return DragHandle::TopLeft;
    }
    if (nearPt(screenRect.topRight())) {
        return DragHandle::TopRight;
    }
    if (nearPt(screenRect.bottomLeft())) {
        return DragHandle::BottomLeft;
    }
    if (nearPt(screenRect.bottomRight())) {
        return DragHandle::BottomRight;
    }

    const QPointF midTop(screenRect.center().x(), screenRect.top());
    const QPointF midBottom(screenRect.center().x(), screenRect.bottom());
    const QPointF midLeft(screenRect.left(), screenRect.center().y());
    const QPointF midRight(screenRect.right(), screenRect.center().y());

    if (nearPt(midTop) || (std::fabs(sp.y() - screenRect.top()) <= 6.0 && sp.x() >= screenRect.left() && sp.x() <= screenRect.right())) {
        return DragHandle::Top;
    }
    if (nearPt(midBottom) || (std::fabs(sp.y() - screenRect.bottom()) <= 6.0 && sp.x() >= screenRect.left() && sp.x() <= screenRect.right())) {
        return DragHandle::Bottom;
    }
    if (nearPt(midLeft) || (std::fabs(sp.x() - screenRect.left()) <= 6.0 && sp.y() >= screenRect.top() && sp.y() <= screenRect.bottom())) {
        return DragHandle::Left;
    }
    if (nearPt(midRight) || (std::fabs(sp.x() - screenRect.right()) <= 6.0 && sp.y() >= screenRect.top() && sp.y() <= screenRect.bottom())) {
        return DragHandle::Right;
    }

    if (screenRect.contains(sp)) {
        return DragHandle::MoveInside;
    }
    return DragHandle::CreateNew;
}

QCursor CropTool::hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const
{
    const DragHandle h = (m_activeHandle != DragHandle::None) ? m_activeHandle : hitTestHandle(ctx, canvasPos);
    switch (h) {
    case DragHandle::TopLeft:
    case DragHandle::BottomRight:
        return Qt::SizeFDiagCursor;
    case DragHandle::TopRight:
    case DragHandle::BottomLeft:
        return Qt::SizeBDiagCursor;
    case DragHandle::Top:
    case DragHandle::Bottom:
        return Qt::SizeVerCursor;
    case DragHandle::Left:
    case DragHandle::Right:
        return Qt::SizeHorCursor;
    case DragHandle::MoveInside:
        return Qt::SizeAllCursor;
    default:
        return Qt::CrossCursor;
    }
}

void CropTool::onPointerPress(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    m_lastContext = ctx;
    if (btn != Qt::LeftButton) {
        return;
    }
    m_activeHandle = hitTestHandle(ctx, canvasPos);
    m_dragStartCanvas = canvasPos;
    m_dragStartRect = m_cropRect;
}

void CropTool::onPointerMove(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButtons btns,
    Qt::KeyboardModifiers mods)
{
    m_lastContext = ctx;
    if (!(btns & Qt::LeftButton) || m_activeHandle == DragHandle::None) {
        return;
    }

    const int dx = static_cast<int>(std::lround(canvasPos.x() - m_dragStartCanvas.x()));
    const int dy = static_cast<int>(std::lround(canvasPos.y() - m_dragStartCanvas.y()));

    double lockedRatio = targetAspectRatio(ctx);
    if (lockedRatio <= 0.0 && (mods & Qt::ShiftModifier) && m_dragStartRect.height() > 0) {
        lockedRatio = static_cast<double>(m_dragStartRect.width()) / static_cast<double>(m_dragStartRect.height());
    }

    if (m_activeHandle == DragHandle::MoveInside) {
        setCropRect(m_dragStartRect.translated(dx, dy));
        return;
    }

    if (m_activeHandle == DragHandle::CreateNew) {
        const int x0 = static_cast<int>(std::lround(m_dragStartCanvas.x()));
        const int y0 = static_cast<int>(std::lround(m_dragStartCanvas.y()));
        int x1 = static_cast<int>(std::lround(canvasPos.x()));
        int y1 = static_cast<int>(std::lround(canvasPos.y()));
        if (lockedRatio > 0.0) {
            const int aw = std::max(1, std::abs(x1 - x0));
            const int ah = std::max(1, static_cast<int>(std::lround(static_cast<double>(aw) / lockedRatio)));
            y1 = (y1 >= y0) ? (y0 + ah) : (y0 - ah);
        }
        setCropRect(normalizedPositiveRect(x0, y0, x1, y1));
        return;
    }

    int left = m_dragStartRect.left();
    int top = m_dragStartRect.top();
    int right = m_dragStartRect.left() + m_dragStartRect.width();
    int bottom = m_dragStartRect.top() + m_dragStartRect.height();

    switch (m_activeHandle) {
    case DragHandle::TopLeft:
        left += dx;
        top += dy;
        break;
    case DragHandle::TopRight:
        right += dx;
        top += dy;
        break;
    case DragHandle::BottomLeft:
        left += dx;
        bottom += dy;
        break;
    case DragHandle::BottomRight:
        right += dx;
        bottom += dy;
        break;
    case DragHandle::Top:
        top += dy;
        break;
    case DragHandle::Bottom:
        bottom += dy;
        break;
    case DragHandle::Left:
        left += dx;
        break;
    case DragHandle::Right:
        right += dx;
        break;
    default:
        break;
    }

    // 防止边线反向穿越导致零尺寸
    if (left >= right) {
        if (m_activeHandle == DragHandle::Left || m_activeHandle == DragHandle::TopLeft || m_activeHandle == DragHandle::BottomLeft) {
            left = right - 1;
        } else {
            right = left + 1;
        }
    }
    if (top >= bottom) {
        if (m_activeHandle == DragHandle::Top || m_activeHandle == DragHandle::TopLeft || m_activeHandle == DragHandle::TopRight) {
            top = bottom - 1;
        } else {
            bottom = top + 1;
        }
    }

    if (lockedRatio > 0.0) {
        const int w = std::max(1, right - left);
        const int h = std::max(1, bottom - top);
        if (m_activeHandle == DragHandle::Top || m_activeHandle == DragHandle::Bottom) {
            const int targetW = std::max(1, static_cast<int>(std::lround(static_cast<double>(h) * lockedRatio)));
            const int cx = (left + right) / 2;
            left = cx - targetW / 2;
            right = left + targetW;
        } else if (m_activeHandle == DragHandle::Left || m_activeHandle == DragHandle::Right) {
            const int targetH = std::max(1, static_cast<int>(std::lround(static_cast<double>(w) / lockedRatio)));
            const int cy = (top + bottom) / 2;
            top = cy - targetH / 2;
            bottom = top + targetH;
        } else {
            const int targetH = std::max(1, static_cast<int>(std::lround(static_cast<double>(w) / lockedRatio)));
            if (m_activeHandle == DragHandle::TopLeft || m_activeHandle == DragHandle::TopRight) {
                top = bottom - targetH;
            } else {
                bottom = top + targetH;
            }
        }
    }

    setCropRect(QRect(left, top, std::max(1, right - left), std::max(1, bottom - top)));
}

void CropTool::onPointerRelease(
    const ToolContext& /*ctx*/,
    const QPointF& /*canvasPos*/,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    if (btn == Qt::LeftButton) {
        m_activeHandle = DragHandle::None;
    }
}

void CropTool::onDoubleClick(const ToolContext& ctx, const QPointF& canvasPos, Qt::MouseButton btn)
{
    if (btn == Qt::LeftButton && hitTestHandle(ctx, canvasPos) == DragHandle::MoveInside) {
        commitCrop(ctx);
    }
}

bool CropTool::onKeyPress(const ToolContext& ctx, QKeyEvent* event)
{
    if (!event) {
        return false;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        commitCrop(ctx);
        return true;
    }
    if (event->key() == Qt::Key_Escape) {
        resetCrop(ctx);
        emit cropCancelled();
        return true;
    }
    return false;
}

void CropTool::paintOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (!ctx.viewportTransform || !m_cropRect.isValid()) {
        return;
    }

    const QSize vpSize = ctx.viewportTransform->viewportSize();
    const QPointF tl = ctx.viewportTransform->canvasToScreen(QPointF(m_cropRect.left(), m_cropRect.top()));
    const QPointF br = ctx.viewportTransform->canvasToScreen(
        QPointF(m_cropRect.left() + m_cropRect.width(), m_cropRect.top() + m_cropRect.height()));
    const QRectF cropScreen(tl, br);

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);

    // 1. 裁剪框外部暗色遮罩 (Photoshop Crop Shield)
    QPainterPath shieldPath;
    shieldPath.setFillRule(Qt::OddEvenFill);
    shieldPath.addRect(QRectF(0.0, 0.0, vpSize.width(), vpSize.height()));
    shieldPath.addRect(cropScreen);
    painter.fillPath(shieldPath, QColor(0, 0, 0, 155));

    // 2. 三分法参考线
    if (m_showRuleOfThirds && cropScreen.width() >= 24.0 && cropScreen.height() >= 24.0) {
        painter.setPen(QPen(QColor(255, 255, 255, 95), 1.0));
        const double thirdW = cropScreen.width() / 3.0;
        const double thirdH = cropScreen.height() / 3.0;
        for (int i = 1; i <= 2; ++i) {
            const double gx = cropScreen.left() + thirdW * i;
            const double gy = cropScreen.top() + thirdH * i;
            painter.drawLine(QPointF(gx, cropScreen.top()), QPointF(gx, cropScreen.bottom()));
            painter.drawLine(QPointF(cropScreen.left(), gy), QPointF(cropScreen.right(), gy));
        }
    }

    // 3. 裁剪框外框白线
    painter.setPen(QPen(QColor(245, 245, 245, 235), 1.5));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(cropScreen);

    // 4. Photoshop 风格 8 手柄（四角 L 形粗折线 + 四边中点短粗条）
    constexpr double kCornerLen = 16.0;
    constexpr double kEdgeHalfLen = 10.0;

    auto drawBoldSegment = [&](const QPointF& a, const QPointF& b) {
        painter.setPen(QPen(QColor(0, 0, 0, 190), 5.0, Qt::SolidLine, Qt::FlatCap));
        painter.drawLine(a, b);
        painter.setPen(QPen(QColor(250, 250, 250), 3.0, Qt::SolidLine, Qt::FlatCap));
        painter.drawLine(a, b);
    };

    const double L = cropScreen.left();
    const double R = cropScreen.right();
    const double T = cropScreen.top();
    const double B = cropScreen.bottom();
    const double CX = cropScreen.center().x();
    const double CY = cropScreen.center().y();

    // 四角 L 形手柄
    drawBoldSegment(QPointF(L, T), QPointF(L + kCornerLen, T));
    drawBoldSegment(QPointF(L, T), QPointF(L, T + kCornerLen));
    drawBoldSegment(QPointF(R, T), QPointF(R - kCornerLen, T));
    drawBoldSegment(QPointF(R, T), QPointF(R, T + kCornerLen));
    drawBoldSegment(QPointF(L, B), QPointF(L + kCornerLen, B));
    drawBoldSegment(QPointF(L, B), QPointF(L, B - kCornerLen));
    drawBoldSegment(QPointF(R, B), QPointF(R - kCornerLen, B));
    drawBoldSegment(QPointF(R, B), QPointF(R, B - kCornerLen));

    // 四边中点手柄
    drawBoldSegment(QPointF(CX - kEdgeHalfLen, T), QPointF(CX + kEdgeHalfLen, T));
    drawBoldSegment(QPointF(CX - kEdgeHalfLen, B), QPointF(CX + kEdgeHalfLen, B));
    drawBoldSegment(QPointF(L, CY - kEdgeHalfLen), QPointF(L, CY + kEdgeHalfLen));
    drawBoldSegment(QPointF(R, CY - kEdgeHalfLen), QPointF(R, CY + kEdgeHalfLen));

    // 5. 实时尺寸标注徽章
    const QString badgeText = QStringLiteral("%1 × %2 px").arg(m_cropRect.width()).arg(m_cropRect.height());
    QFont badgeFont(QStringLiteral("Microsoft YaHei UI"), 9);
    painter.setFont(badgeFont);
    const QFontMetrics fm(badgeFont);
    const QSize textSize = fm.size(Qt::TextSingleLine, badgeText);
    const QRectF badgeRect(
        std::clamp(cropScreen.right() - textSize.width() - 18.0, 8.0, std::max(8.0, vpSize.width() - textSize.width() - 24.0)),
        std::clamp(cropScreen.top() - textSize.height() - 14.0, 8.0, std::max(8.0, vpSize.height() - textSize.height() - 16.0)),
        textSize.width() + 14.0,
        textSize.height() + 6.0);

    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(QColor(0x52, 0x94, 0xE2), 1.0));
    painter.setBrush(QColor(24, 24, 24, 225));
    painter.drawRoundedRect(badgeRect, 3.0, 3.0);
    painter.setPen(QColor(0xF0, 0xF0, 0xF0));
    painter.drawText(badgeRect, Qt::AlignCenter, badgeText);

    painter.restore();
}

} // namespace yh::editor
