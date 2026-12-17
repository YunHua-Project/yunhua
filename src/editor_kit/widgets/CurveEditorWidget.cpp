#include "editor_kit/widgets/CurveEditorWidget.h"

#include <QFont>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>

#include <algorithm>
#include <cmath>

namespace yh::editor {

namespace {

constexpr int kMaxCurvePoints = 16;
constexpr double kPointHitRadiusPx = 9.0;
constexpr double kDragOutDeleteMarginPx = 26.0;

} // namespace

CurveEditorWidget::CurveEditorWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("curveEditorWidget"));
    setMinimumWidth(0);
    setFixedHeight(168);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setFocusPolicy(Qt::ClickFocus);
    setMouseTracking(true);
}

void CurveEditorWidget::setChannel(algo::CurveChannel channel)
{
    if (m_channel == channel) {
        return;
    }
    m_channel = channel;
    update();
}

void CurveEditorWidget::setControlPoints(const std::vector<algo::CurvePoint>& points)
{
    m_points = points;
    normalizePoints();
    if (m_selectedIndex >= static_cast<int>(m_points.size())) {
        m_selectedIndex = -1;
    }
    update();
    emitSelectedPoint();
}

void CurveEditorWidget::setHistogram(const std::array<int, 256>& histogram)
{
    m_histogram = histogram;
    update();
}

bool CurveEditorWidget::isSelectedDeletable() const noexcept
{
    return m_selectedIndex > 0 && m_selectedIndex + 1 < static_cast<int>(m_points.size());
}

void CurveEditorWidget::setSelectedPointCoords(int x, int y)
{
    if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_points.size())) {
        return;
    }

    int clampedX = std::clamp(x, 0, 255);
    const int clampedY = std::clamp(y, 0, 255);
    if (m_selectedIndex > 0) {
        clampedX = std::max(clampedX, m_points[static_cast<std::size_t>(m_selectedIndex - 1)].x + 1);
    }
    if (m_selectedIndex + 1 < static_cast<int>(m_points.size())) {
        clampedX = std::min(clampedX, m_points[static_cast<std::size_t>(m_selectedIndex + 1)].x - 1);
    }

    auto& pt = m_points[static_cast<std::size_t>(m_selectedIndex)];
    if (pt.x == clampedX && pt.y == clampedY) {
        return;
    }
    pt.x = clampedX;
    pt.y = clampedY;
    update();
    emitSelectedPoint();
    emit pointsCommitted(m_points);
}

bool CurveEditorWidget::deleteSelectedPoint()
{
    if (!isSelectedDeletable()) {
        return false;
    }
    m_points.erase(m_points.begin() + m_selectedIndex);
    m_selectedIndex = std::clamp(m_selectedIndex - 1, 0, static_cast<int>(m_points.size()) - 1);
    update();
    emitSelectedPoint();
    emit pointsCommitted(m_points);
    return true;
}

QRectF CurveEditorWidget::plotRect() const noexcept
{
    constexpr double kPadL = 9.0;
    constexpr double kPadR = 9.0;
    constexpr double kPadT = 9.0;
    constexpr double kPadB = 9.0;
    const double w = std::max(24.0, static_cast<double>(width()) - kPadL - kPadR);
    const double h = std::max(24.0, static_cast<double>(height()) - kPadT - kPadB);
    return QRectF(kPadL, kPadT, w, h);
}

QPointF CurveEditorWidget::valueToWidget(int x, int y) const noexcept
{
    const QRectF r = plotRect();
    const double wx = r.left() + (static_cast<double>(std::clamp(x, 0, 255)) / 255.0) * r.width();
    const double wy = r.bottom() - (static_cast<double>(std::clamp(y, 0, 255)) / 255.0) * r.height();
    return QPointF(wx, wy);
}

algo::CurvePoint CurveEditorWidget::widgetToValue(const QPointF& pos) const noexcept
{
    const QRectF r = plotRect();
    const double nx = (pos.x() - r.left()) / std::max(1.0, r.width());
    const double ny = (r.bottom() - pos.y()) / std::max(1.0, r.height());
    return algo::CurvePoint{
        std::clamp(static_cast<int>(std::lround(nx * 255.0)), 0, 255),
        std::clamp(static_cast<int>(std::lround(ny * 255.0)), 0, 255),
    };
}

int CurveEditorWidget::hitTestPoint(const QPointF& pos) const noexcept
{
    int best = -1;
    double bestDist = kPointHitRadiusPx;
    for (std::size_t i = 0; i < m_points.size(); ++i) {
        const QPointF wp = valueToWidget(m_points[i].x, m_points[i].y);
        const double d = std::hypot(pos.x() - wp.x(), pos.y() - wp.y());
        if (d <= bestDist) {
            bestDist = d;
            best = static_cast<int>(i);
        }
    }
    return best;
}

void CurveEditorWidget::normalizePoints()
{
    if (m_points.size() < 2) {
        m_points = {{0, 0}, {255, 255}};
        return;
    }
    for (auto& pt : m_points) {
        pt.x = std::clamp(pt.x, 0, 255);
        pt.y = std::clamp(pt.y, 0, 255);
    }
    std::sort(m_points.begin(), m_points.end(), [](const algo::CurvePoint& a, const algo::CurvePoint& b) {
        return a.x < b.x;
    });
    std::vector<algo::CurvePoint> uniq;
    uniq.reserve(m_points.size());
    for (const auto& pt : m_points) {
        if (!uniq.empty() && uniq.back().x == pt.x) {
            uniq.back().y = pt.y;
        } else {
            uniq.push_back(pt);
        }
    }
    if (uniq.size() < 2) {
        m_points = {{0, 0}, {255, 255}};
    } else {
        m_points = std::move(uniq);
    }
}

void CurveEditorWidget::emitSelectedPoint()
{
    if (m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(m_points.size())) {
        const auto& pt = m_points[static_cast<std::size_t>(m_selectedIndex)];
        emit selectedPointChanged(m_selectedIndex, pt.x, pt.y, isSelectedDeletable());
    } else {
        emit selectedPointChanged(-1, 0, 0, false);
    }
}

QColor CurveEditorWidget::channelStrokeColor() const noexcept
{
    switch (m_channel) {
    case algo::CurveChannel::Rgb:
        return QColor(0xE8, 0xE8, 0xE8);
    case algo::CurveChannel::Red:
        return QColor(0xEB, 0x64, 0x64);
    case algo::CurveChannel::Green:
        return QColor(0x52, 0xC8, 0x7A);
    case algo::CurveChannel::Blue:
        return QColor(0x52, 0x94, 0xE2);
    }
    return QColor(0xE8, 0xE8, 0xE8);
}

void CurveEditorWidget::paintEvent(QPaintEvent* /*event*/)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // 暗色外框
    p.setPen(QPen(QColor(0x44, 0x44, 0x44), 1.0));
    p.setBrush(QColor(0x24, 0x24, 0x24));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);

    const QRectF r = plotRect();
    p.setPen(QPen(QColor(0x36, 0x36, 0x36), 1.0));
    p.setBrush(QColor(0x1B, 0x1B, 0x1B));
    p.drawRect(r);

    p.save();
    p.setClipRect(r);

    // 亮度直方图背景（对数柔化避免峰值压扁暗部/亮部细节）
    int maxHist = 0;
    for (int v : m_histogram) {
        maxHist = std::max(maxHist, v);
    }
    if (maxHist > 0) {
        const double logMax = std::log1p(static_cast<double>(maxHist));
        QPainterPath histPath;
        histPath.moveTo(r.left(), r.bottom());
        for (int i = 0; i < 256; ++i) {
            const double ratio = std::log1p(static_cast<double>(m_histogram[static_cast<std::size_t>(i)])) / logMax;
            const double x = r.left() + (static_cast<double>(i) / 255.0) * r.width();
            const double y = r.bottom() - ratio * r.height() * 0.88;
            histPath.lineTo(x, y);
        }
        histPath.lineTo(r.right(), r.bottom());
        histPath.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x78, 0x8D, 0xA6, 68));
        p.drawPath(histPath);
    }

    // 4×4 网格线
    p.setPen(QPen(QColor(0x2E, 0x2E, 0x2E), 1.0));
    for (int i = 1; i <= 3; ++i) {
        const double gx = r.left() + r.width() * (static_cast<double>(i) / 4.0);
        const double gy = r.top() + r.height() * (static_cast<double>(i) / 4.0);
        p.drawLine(QPointF(gx, r.top()), QPointF(gx, r.bottom()));
        p.drawLine(QPointF(r.left(), gy), QPointF(r.right(), gy));
    }

    // 45° 恒等参考基线
    p.setPen(QPen(QColor(0x4C, 0x4C, 0x4C), 1.0, Qt::DashLine));
    p.drawLine(r.bottomLeft(), r.topRight());

    // 构建求值控制点（若当前正在把内部点拖离画框准备删除，实时预览删除后的曲线）
    std::vector<algo::CurvePoint> evalPoints = m_points;
    if (m_dragging && m_dragPendingDelete && isSelectedDeletable()) {
        evalPoints.erase(evalPoints.begin() + m_selectedIndex);
    }

    const std::array<float, 256> lut = algo::evaluateCurveLut(evalPoints);
    QPainterPath curvePath;
    for (int x = 0; x < 256; ++x) {
        const double px = r.left() + (static_cast<double>(x) / 255.0) * r.width();
        const double py = r.bottom() - static_cast<double>(lut[static_cast<std::size_t>(x)]) * r.height();
        if (x == 0) {
            curvePath.moveTo(px, py);
        } else {
            curvePath.lineTo(px, py);
        }
    }

    const QColor strokeColor = channelStrokeColor();
    p.setPen(QPen(strokeColor, 1.8));
    p.setBrush(Qt::NoBrush);
    p.drawPath(curvePath);

    // 选中点轻十字辅线 + 坐标角标
    if (m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(m_points.size()) && !m_dragPendingDelete) {
        const auto& sp = m_points[static_cast<std::size_t>(m_selectedIndex)];
        const QPointF swp = valueToWidget(sp.x, sp.y);
        p.setPen(QPen(QColor(0x52, 0x94, 0xE2, 90), 1.0, Qt::DotLine));
        p.drawLine(QPointF(swp.x(), r.top()), QPointF(swp.x(), r.bottom()));
        p.drawLine(QPointF(r.left(), swp.y()), QPointF(r.right(), swp.y()));

        QFont hudFont(QStringLiteral("Microsoft YaHei UI"));
        hudFont.setPixelSize(10);
        p.setFont(hudFont);
        const QString coordText = QStringLiteral("%1 → %2").arg(sp.x).arg(sp.y);
        const QFontMetrics fm(hudFont);
        const int tw = fm.horizontalAdvance(coordText) + 10;
        const QRectF pill(r.left() + 4.0, r.top() + 4.0, static_cast<double>(tw), 16.0);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(22, 24, 28, 195));
        p.drawRoundedRect(pill, 3.0, 3.0);
        p.setPen(QColor(0xD8, 0xE4, 0xF2));
        p.drawText(pill, Qt::AlignCenter, coordText);
    }

    p.restore();

    // 绘制控制点手柄（允许轻微超出内框边缘以保持清晰圆角）
    for (std::size_t i = 0; i < m_points.size(); ++i) {
        if (m_dragging && m_dragPendingDelete && static_cast<int>(i) == m_selectedIndex) {
            continue;
        }
        const bool selected = (static_cast<int>(i) == m_selectedIndex);
        const QPointF wp = valueToWidget(m_points[i].x, m_points[i].y);
        const double radius = selected ? 4.4 : 3.6;
        p.setPen(QPen(selected ? QColor(0xFF, 0xFF, 0xFF) : strokeColor, selected ? 1.6 : 1.3));
        p.setBrush(selected ? QColor(0x52, 0x94, 0xE2) : QColor(0x1E, 0x1E, 0x1E));
        p.drawEllipse(wp, radius, radius);
    }
}

void CurveEditorWidget::mousePressEvent(QMouseEvent* event)
{
    if (!event) {
        return;
    }

    const QPointF pos = event->position();
    const int hit = hitTestPoint(pos);

    if (event->button() == Qt::RightButton) {
        if (hit > 0 && hit + 1 < static_cast<int>(m_points.size())) {
            m_selectedIndex = hit;
            deleteSelectedPoint();
        }
        event->accept();
        return;
    }

    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }

    setFocus(Qt::MouseFocusReason);
    m_dirtySincePress = false;
    m_dragPendingDelete = false;

    if (hit >= 0) {
        m_selectedIndex = hit;
        m_dragging = true;
        update();
        emitSelectedPoint();
        event->accept();
        return;
    }

    if (plotRect().adjusted(-6.0, -6.0, 6.0, 6.0).contains(pos)
        && static_cast<int>(m_points.size()) < kMaxCurvePoints) {
        const algo::CurvePoint candidate = widgetToValue(pos);
        // 避免与现有控制点 X 坐标完全重合
        const bool duplicateX = std::any_of(
            m_points.begin(),
            m_points.end(),
            [&](const algo::CurvePoint& pt) { return pt.x == candidate.x; });
        if (!duplicateX) {
            m_points.push_back(candidate);
            normalizePoints();
            for (std::size_t i = 0; i < m_points.size(); ++i) {
                if (m_points[i].x == candidate.x && m_points[i].y == candidate.y) {
                    m_selectedIndex = static_cast<int>(i);
                    break;
                }
            }
            m_dragging = true;
            m_dirtySincePress = true;
            update();
            emitSelectedPoint();
            emit pointsPreviewChanged(m_points);
        }
    }
    event->accept();
}

void CurveEditorWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (!event || !m_dragging || m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_points.size())) {
        QWidget::mouseMoveEvent(event);
        return;
    }

    const QPointF pos = event->position();
    const QRectF r = plotRect();

    // 内部点拖离画框边缘较远时，进入待删除预览状态（与 PS 曲线交互一致）
    const bool outOfBounds = pos.x() < r.left() - kDragOutDeleteMarginPx
        || pos.x() > r.right() + kDragOutDeleteMarginPx
        || pos.y() < r.top() - kDragOutDeleteMarginPx
        || pos.y() > r.bottom() + kDragOutDeleteMarginPx;

    if (isSelectedDeletable() && outOfBounds) {
        if (!m_dragPendingDelete) {
            m_dragPendingDelete = true;
            m_dirtySincePress = true;
            std::vector<algo::CurvePoint> preview = m_points;
            preview.erase(preview.begin() + m_selectedIndex);
            update();
            emit pointsPreviewChanged(preview);
        }
        event->accept();
        return;
    }

    m_dragPendingDelete = false;
    const algo::CurvePoint raw = widgetToValue(pos);
    int minX = (m_selectedIndex > 0)
        ? (m_points[static_cast<std::size_t>(m_selectedIndex - 1)].x + 1)
        : 0;
    int maxX = (m_selectedIndex + 1 < static_cast<int>(m_points.size()))
        ? (m_points[static_cast<std::size_t>(m_selectedIndex + 1)].x - 1)
        : 255;

    const int nextX = std::clamp(raw.x, minX, maxX);
    const int nextY = std::clamp(raw.y, 0, 255);
    auto& pt = m_points[static_cast<std::size_t>(m_selectedIndex)];
    if (pt.x != nextX || pt.y != nextY) {
        pt.x = nextX;
        pt.y = nextY;
        m_dirtySincePress = true;
        update();
        emitSelectedPoint();
        emit pointsPreviewChanged(m_points);
    }
    event->accept();
}

void CurveEditorWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (!event || event->button() != Qt::LeftButton || !m_dragging) {
        QWidget::mouseReleaseEvent(event);
        return;
    }

    m_dragging = false;
    if (m_dragPendingDelete && isSelectedDeletable()) {
        m_dragPendingDelete = false;
        m_points.erase(m_points.begin() + m_selectedIndex);
        m_selectedIndex = std::clamp(m_selectedIndex - 1, 0, static_cast<int>(m_points.size()) - 1);
        update();
        emitSelectedPoint();
        emit pointsCommitted(m_points);
    } else if (m_dirtySincePress) {
        m_dirtySincePress = false;
        update();
        emit pointsCommitted(m_points);
    }
    event->accept();
}

void CurveEditorWidget::keyPressEvent(QKeyEvent* event)
{
    if (event && (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace)) {
        if (deleteSelectedPoint()) {
            event->accept();
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

} // namespace yh::editor
