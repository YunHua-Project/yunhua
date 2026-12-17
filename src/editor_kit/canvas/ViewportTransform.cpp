#include "editor_kit/canvas/ViewportTransform.h"

#include <algorithm>
#include <cmath>

namespace yh::editor {

void ViewportTransform::setCanvasSize(const QSize& size)
{
    if (size.isValid()) {
        m_canvasSize = size;
    }
}

void ViewportTransform::setViewportSize(const QSize& size)
{
    if (size.isValid()) {
        m_viewportSize = size;
    }
}

int ViewportTransform::zoomPercent() const noexcept
{
    return static_cast<int>(std::lround(m_zoom * 100.0));
}

void ViewportTransform::setZoom(double zoom)
{
    m_zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
}

void ViewportTransform::zoomAroundScreenPoint(double factor, const QPointF& screenPos)
{
    const QPointF anchorCanvas = screenToCanvas(screenPos);
    const double nextZoom = std::clamp(m_zoom * factor, kMinZoom, kMaxZoom);
    if (std::fabs(nextZoom - m_zoom) < 1e-6) {
        return;
    }
    m_zoom = nextZoom;

    const QPointF newScreenPos = canvasToScreen(anchorCanvas);
    m_panOffset += (screenPos - newScreenPos);
}

void ViewportTransform::fitToViewport(double paddingPx)
{
    if (!m_canvasSize.isValid() || !m_viewportSize.isValid()) {
        return;
    }

    const double availW = std::max(1.0, static_cast<double>(m_viewportSize.width()) - paddingPx * 2.0);
    const double availH = std::max(1.0, static_cast<double>(m_viewportSize.height()) - paddingPx * 2.0);

    const double scaleX = availW / static_cast<double>(m_canvasSize.width());
    const double scaleY = availH / static_cast<double>(m_canvasSize.height());
    m_zoom = std::clamp(std::min(scaleX, scaleY), kMinZoom, kMaxZoom);
    m_panOffset = QPointF(0.0, 0.0);
}

void ViewportTransform::resetToActualPixels()
{
    m_zoom = 1.0;
    m_panOffset = QPointF(0.0, 0.0);
}

QPointF ViewportTransform::canvasToScreen(const QPointF& canvasPos) const noexcept
{
    const double vpCenterX = static_cast<double>(m_viewportSize.width()) * 0.5 + m_panOffset.x();
    const double vpCenterY = static_cast<double>(m_viewportSize.height()) * 0.5 + m_panOffset.y();
    const double canvasCenterX = static_cast<double>(m_canvasSize.width()) * 0.5;
    const double canvasCenterY = static_cast<double>(m_canvasSize.height()) * 0.5;

    return QPointF(
        vpCenterX + (canvasPos.x() - canvasCenterX) * m_zoom,
        vpCenterY + (canvasPos.y() - canvasCenterY) * m_zoom);
}

QPointF ViewportTransform::screenToCanvas(const QPointF& screenPos) const noexcept
{
    const double vpCenterX = static_cast<double>(m_viewportSize.width()) * 0.5 + m_panOffset.x();
    const double vpCenterY = static_cast<double>(m_viewportSize.height()) * 0.5 + m_panOffset.y();
    const double canvasCenterX = static_cast<double>(m_canvasSize.width()) * 0.5;
    const double canvasCenterY = static_cast<double>(m_canvasSize.height()) * 0.5;

    return QPointF(
        canvasCenterX + (screenPos.x() - vpCenterX) / m_zoom,
        canvasCenterY + (screenPos.y() - vpCenterY) / m_zoom);
}

QRectF ViewportTransform::canvasRectInScreen() const noexcept
{
    const QPointF topLeft = canvasToScreen(QPointF(0.0, 0.0));
    const QPointF bottomRight = canvasToScreen(
        QPointF(static_cast<double>(m_canvasSize.width()), static_cast<double>(m_canvasSize.height())));
    return QRectF(topLeft, bottomRight);
}

} // namespace yh::editor
