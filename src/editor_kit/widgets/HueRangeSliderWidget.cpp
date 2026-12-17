#include "editor_kit/widgets/HueRangeSliderWidget.h"

#include <QFont>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>

#include <algorithm>
#include <cmath>

namespace yh::editor {

namespace {

QColor hslToQColor(double hueDeg, double sat01, double light01)
{
    double h = std::fmod(hueDeg, 360.0);
    if (h < 0.0) {
        h += 360.0;
    }
    const double s = std::clamp(sat01, 0.0, 1.0);
    const double l = std::clamp(light01, 0.0, 1.0);
    const double c = (1.0 - std::abs(2.0 * l - 1.0)) * s;
    const double x = c * (1.0 - std::abs(std::fmod(h / 60.0, 2.0) - 1.0));
    const double m = l - c * 0.5;
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    if (h < 60.0) {
        r = c; g = x; b = 0.0;
    } else if (h < 120.0) {
        r = x; g = c; b = 0.0;
    } else if (h < 180.0) {
        r = 0.0; g = c; b = x;
    } else if (h < 240.0) {
        r = 0.0; g = x; b = c;
    } else if (h < 300.0) {
        r = x; g = 0.0; b = c;
    } else {
        r = c; g = 0.0; b = x;
    }
    return QColor(
        std::clamp(static_cast<int>(std::lround((r + m) * 255.0)), 0, 255),
        std::clamp(static_cast<int>(std::lround((g + m) * 255.0)), 0, 255),
        std::clamp(static_cast<int>(std::lround((b + m) * 255.0)), 0, 255));
}

} // namespace

HueRangeSliderWidget::HueRangeSliderWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("hueRangeSliderWidget"));
    setMinimumWidth(0);
    setFixedHeight(64);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setMouseTracking(true);
    setToolTip(QStringLiteral(
        "拖拽两侧三角调整羽化过渡，拖拽竖线调整核心色域，拖核心整体平移；\n"
        "按住 Ctrl 拖拽可旋转光谱中心，双击恢复默认。"));
}

void HueRangeSliderWidget::setActive(bool active)
{
    if (m_active == active) {
        return;
    }
    m_active = active;
    update();
}

void HueRangeSliderWidget::setHueRange(const algo::HueRange& range)
{
    if (m_range == range) {
        return;
    }
    m_range = range;
    update();
}

void HueRangeSliderWidget::setAdjustmentPreview(int hueShiftDeg, int saturationPct, int lightnessPct)
{
    if (m_hueShift == hueShiftDeg && m_satShift == saturationPct && m_lightShift == lightnessPct) {
        return;
    }
    m_hueShift = hueShiftDeg;
    m_satShift = saturationPct;
    m_lightShift = lightnessPct;
    update();
}

QRectF HueRangeSliderWidget::trackRect() const noexcept
{
    return QRectF(8.0, 6.0, std::max(24.0, static_cast<double>(width()) - 16.0), static_cast<double>(height()) - 12.0);
}

int HueRangeSliderWidget::wrapDeg(double deg) noexcept
{
    int v = static_cast<int>(std::lround(std::fmod(deg, 360.0)));
    if (v < 0) {
        v += 360;
    }
    return v % 360;
}

double HueRangeSliderWidget::cwDist(double fromDeg, double toDeg) noexcept
{
    double d = std::fmod(toDeg - fromDeg, 360.0);
    if (d < 0.0) {
        d += 360.0;
    }
    return d;
}

double HueRangeSliderWidget::hueToX(double hueDeg) const noexcept
{
    const QRectF r = trackRect();
    const double rel = cwDist(m_spectrumOffsetDeg, hueDeg);
    return r.left() + (rel / 360.0) * r.width();
}

double HueRangeSliderWidget::xToHue(double x) const noexcept
{
    const QRectF r = trackRect();
    const double frac = std::clamp((x - r.left()) / std::max(1.0, r.width()), 0.0, 1.0);
    return std::fmod(m_spectrumOffsetDeg + frac * 360.0, 360.0);
}

HueRangeSliderWidget::DragTarget HueRangeSliderWidget::hitTest(const QPointF& pos) const noexcept
{
    if (!m_active) {
        return DragTarget::None;
    }
    const QRectF r = trackRect();
    const double bandTop = r.top() + 13.0;
    const double bandBottom = r.bottom() - 13.0;
    if (pos.y() < bandTop - 5.0 || pos.y() > bandBottom + 5.0) {
        return DragTarget::None;
    }

    struct HandleCandidate {
        DragTarget target;
        double x;
    };
    const HandleCandidate handles[] = {
        {DragTarget::InnerLeft, hueToX(m_range.innerLeft)},
        {DragTarget::InnerRight, hueToX(m_range.innerRight)},
        {DragTarget::OuterLeft, hueToX(m_range.outerLeft)},
        {DragTarget::OuterRight, hueToX(m_range.outerRight)},
    };
    DragTarget bestTarget = DragTarget::None;
    double bestDist = 7.5;
    for (const auto& h : handles) {
        const double d = std::abs(pos.x() - h.x);
        if (d <= bestDist) {
            bestDist = d;
            bestTarget = h.target;
        }
    }
    if (bestTarget != DragTarget::None) {
        return bestTarget;
    }

    const double clickHue = xToHue(pos.x());
    if (algo::evaluateHueRangeWeight(static_cast<float>(clickHue), m_range) > 0.01f) {
        return DragTarget::WholeRange;
    }
    return DragTarget::None;
}

void HueRangeSliderWidget::paintEvent(QPaintEvent* /*event*/)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.setPen(QPen(QColor(0x44, 0x44, 0x44), 1.0));
    p.setBrush(QColor(0x24, 0x24, 0x24));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);

    const QRectF r = trackRect();
    const int barW = std::max(1, static_cast<int>(std::floor(r.width())));
    const QRectF topBar(r.left(), r.top(), r.width(), 12.0);
    const QRectF midBand(r.left(), r.top() + 15.0, r.width(), std::max(12.0, r.height() - 30.0));
    const QRectF botBar(r.left(), r.bottom() - 12.0, r.width(), 12.0);

    // 1. 上下双光谱带（逐像素绘制，兼顾任意偏移与局部羽化权重）
    p.setRenderHint(QPainter::Antialiasing, false);
    for (int i = 0; i < barW; ++i) {
        const double frac = (static_cast<double>(i) + 0.5) / static_cast<double>(barW);
        const double h = std::fmod(m_spectrumOffsetDeg + frac * 360.0, 360.0);
        const double x = r.left() + static_cast<double>(i);

        p.setPen(hslToQColor(h, 0.90, 0.50));
        p.drawLine(QPointF(x, topBar.top()), QPointF(x, topBar.bottom()));

        const double weight = m_active
            ? static_cast<double>(algo::evaluateHueRangeWeight(static_cast<float>(h), m_range))
            : 1.0;
        const double adjH = h + static_cast<double>(m_hueShift) * weight;
        const double adjS = std::clamp(0.90 * (1.0 + static_cast<double>(m_satShift) * 0.01 * weight), 0.0, 1.0);
        const double adjL = std::clamp(0.50 + static_cast<double>(m_lightShift) * 0.004 * weight, 0.05, 0.95);
        p.setPen(hslToQColor(adjH, adjS, adjL));
        p.drawLine(QPointF(x, botBar.top()), QPointF(x, botBar.bottom()));
    }

    // 谱带细描边
    p.setPen(QPen(QColor(0x16, 0x16, 0x16), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRect(topBar);
    p.drawRect(botBar);

    // 2. 中间范围滑轨
    p.setBrush(QColor(0x1B, 0x1B, 0x1B));
    p.setPen(QPen(QColor(0x36, 0x36, 0x36), 1.0));
    p.drawRect(midBand);

    if (!m_active) {
        p.setRenderHint(QPainter::Antialiasing, true);
        QFont f(QStringLiteral("Microsoft YaHei UI"));
        f.setPixelSize(10);
        p.setFont(f);
        p.setPen(QColor(0x88, 0x88, 0x88));
        p.drawText(midBand, Qt::AlignCenter, QStringLiteral("全图色域生效（选择分色可自定义范围）"));
        return;
    }

    // 按像素绘制羽化与核心激活区（天然支持 360° 环绕）
    for (int i = 0; i < barW; ++i) {
        const double frac = (static_cast<double>(i) + 0.5) / static_cast<double>(barW);
        const double h = std::fmod(m_spectrumOffsetDeg + frac * 360.0, 360.0);
        const float w = algo::evaluateHueRangeWeight(static_cast<float>(h), m_range);
        if (w <= 0.005f) {
            continue;
        }
        const double x = r.left() + static_cast<double>(i);
        if (w >= 0.995f) {
            p.setPen(QColor(0x52, 0x94, 0xE2, 200));
            p.drawLine(QPointF(x, midBand.top() + 2.0), QPointF(x, midBand.bottom() - 2.0));
        } else {
            const int alpha = static_cast<int>(std::lround(45.0 + 135.0 * static_cast<double>(w)));
            p.setPen(QColor(0x52, 0x94, 0xE2, alpha));
            p.drawLine(QPointF(x, midBand.top() + 5.0), QPointF(x, midBand.bottom() - 5.0));
        }
    }

    p.setRenderHint(QPainter::Antialiasing, true);

    auto drawInnerBar = [&](double hueDeg) {
        const double x = hueToX(hueDeg);
        p.setPen(QPen(QColor(0xF0, 0xF4, 0xFA), 2.0));
        p.drawLine(QPointF(x, midBand.top() + 1.0), QPointF(x, midBand.bottom() - 1.0));
    };
    auto drawOuterTriangle = [&](double hueDeg, bool leftSide) {
        const double x = hueToX(hueDeg);
        const double cy = midBand.center().y();
        QPolygonF tri;
        if (leftSide) {
            tri << QPointF(x - 4.0, cy)
                << QPointF(x + 2.5, midBand.top() + 3.0)
                << QPointF(x + 2.5, midBand.bottom() - 3.0);
        } else {
            tri << QPointF(x + 4.0, cy)
                << QPointF(x - 2.5, midBand.top() + 3.0)
                << QPointF(x - 2.5, midBand.bottom() - 3.0);
        }
        p.setPen(QPen(QColor(0x1B, 0x1B, 0x1B), 1.0));
        p.setBrush(QColor(0xD8, 0xE2, 0xEE));
        p.drawPolygon(tri);
    };

    drawInnerBar(m_range.innerLeft);
    drawInnerBar(m_range.innerRight);
    drawOuterTriangle(m_range.outerLeft, true);
    drawOuterTriangle(m_range.outerRight, false);
}

void HueRangeSliderWidget::mousePressEvent(QMouseEvent* event)
{
    if (!event || event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_dragStartX = event->position().x();
    m_dragStartOffset = m_spectrumOffsetDeg;
    m_dragStartRange = m_range;
    m_dirty = false;

    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        m_dragTarget = DragTarget::ShiftSpectrum;
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }

    m_dragTarget = hitTest(event->position());
    if (m_dragTarget != DragTarget::None) {
        setCursor(m_dragTarget == DragTarget::WholeRange ? Qt::ClosedHandCursor : Qt::SizeHorCursor);
    }
    event->accept();
}

void HueRangeSliderWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (!event) {
        return;
    }

    if (m_dragTarget == DragTarget::None) {
        const DragTarget h = hitTest(event->position());
        if (h == DragTarget::WholeRange) {
            setCursor(Qt::OpenHandCursor);
        } else if (h != DragTarget::None) {
            setCursor(Qt::SizeHorCursor);
        } else {
            setCursor(Qt::ArrowCursor);
        }
        event->accept();
        return;
    }

    const QRectF r = trackRect();
    const double dx = event->position().x() - m_dragStartX;
    const double deltaDeg = (dx / std::max(1.0, r.width())) * 360.0;

    if (m_dragTarget == DragTarget::ShiftSpectrum) {
        m_spectrumOffsetDeg = std::fmod(m_dragStartOffset - deltaDeg, 360.0);
        if (m_spectrumOffsetDeg < 0.0) {
            m_spectrumOffsetDeg += 360.0;
        }
        update();
        event->accept();
        return;
    }

    algo::HueRange next = m_dragStartRange;
    const double leftFalloff = cwDist(m_dragStartRange.outerLeft, m_dragStartRange.innerLeft);
    const double coreWidth = cwDist(m_dragStartRange.innerLeft, m_dragStartRange.innerRight);
    const double rightFalloff = cwDist(m_dragStartRange.innerRight, m_dragStartRange.outerRight);

    switch (m_dragTarget) {
    case DragTarget::WholeRange:
        next.outerLeft = wrapDeg(m_dragStartRange.outerLeft + deltaDeg);
        next.innerLeft = wrapDeg(m_dragStartRange.innerLeft + deltaDeg);
        next.innerRight = wrapDeg(m_dragStartRange.innerRight + deltaDeg);
        next.outerRight = wrapDeg(m_dragStartRange.outerRight + deltaDeg);
        break;
    case DragTarget::OuterLeft: {
        const double maxFalloff = std::max(0.0, 355.0 - coreWidth - rightFalloff);
        const double newFalloff = std::clamp(leftFalloff - deltaDeg, 0.0, maxFalloff);
        next.outerLeft = wrapDeg(m_dragStartRange.innerLeft - newFalloff);
        break;
    }
    case DragTarget::InnerLeft: {
        const double minDelta = -leftFalloff;
        const double maxDelta = std::max(0.0, coreWidth - 2.0);
        const double clampedDelta = std::clamp(deltaDeg, minDelta, maxDelta);
        next.innerLeft = wrapDeg(m_dragStartRange.innerLeft + clampedDelta);
        break;
    }
    case DragTarget::InnerRight: {
        const double minDelta = -std::max(0.0, coreWidth - 2.0);
        const double maxDelta = rightFalloff;
        const double clampedDelta = std::clamp(deltaDeg, minDelta, maxDelta);
        next.innerRight = wrapDeg(m_dragStartRange.innerRight + clampedDelta);
        break;
    }
    case DragTarget::OuterRight: {
        const double maxFalloff = std::max(0.0, 355.0 - coreWidth - leftFalloff);
        const double newFalloff = std::clamp(rightFalloff + deltaDeg, 0.0, maxFalloff);
        next.outerRight = wrapDeg(m_dragStartRange.innerRight + newFalloff);
        break;
    }
    default:
        break;
    }

    if (next != m_range) {
        m_range = next;
        m_dirty = true;
        update();
        emit rangePreviewChanged(m_range);
    }
    event->accept();
}

void HueRangeSliderWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (!event || event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    const bool wasDirty = m_dirty;
    m_dragTarget = DragTarget::None;
    m_dirty = false;
    setCursor(Qt::ArrowCursor);
    if (wasDirty) {
        emit rangeCommitted(m_range);
    }
    event->accept();
}

void HueRangeSliderWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event && event->button() == Qt::LeftButton) {
        m_spectrumOffsetDeg = 180.0;
        update();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

} // namespace yh::editor
