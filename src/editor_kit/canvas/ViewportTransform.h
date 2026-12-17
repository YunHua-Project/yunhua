#pragma once

#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QSizeF>

namespace yh::editor {

// 视口坐标变换：负责画布逻辑坐标 <-> 屏幕视口坐标双向映射、缩放与居中适配
class ViewportTransform {
public:
    static constexpr double kMinZoom = 0.05;
    static constexpr double kMaxZoom = 32.0;

    void setCanvasSize(const QSize& size);
    QSize canvasSize() const noexcept { return m_canvasSize; }

    void setViewportSize(const QSize& size);
    QSize viewportSize() const noexcept { return m_viewportSize; }

    double zoom() const noexcept { return m_zoom; }
    int zoomPercent() const noexcept;
    void setZoom(double zoom);
    void zoomAroundScreenPoint(double factor, const QPointF& screenPos);

    QPointF panOffset() const noexcept { return m_panOffset; }
    void setPanOffset(const QPointF& offset) noexcept { m_panOffset = offset; }
    void panBy(const QPointF& deltaScreen) noexcept { m_panOffset += deltaScreen; }

    void fitToViewport(double paddingPx = 28.0);
    void resetToActualPixels();

    QPointF canvasToScreen(const QPointF& canvasPos) const noexcept;
    QPointF screenToCanvas(const QPointF& screenPos) const noexcept;
    QRectF canvasRectInScreen() const noexcept;

private:
    QSize m_canvasSize{1600, 1200};
    QSize m_viewportSize{800, 600};
    double m_zoom = 0.63;
    QPointF m_panOffset{0.0, 0.0};
};

} // namespace yh::editor
