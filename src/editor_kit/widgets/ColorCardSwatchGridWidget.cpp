#include "editor_kit/widgets/ColorCardSwatchGridWidget.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QToolTip>

#include <algorithm>

namespace yh::editor {

namespace {

inline QColor toQColor(algo::Rgb8 c) noexcept
{
    return QColor(c.r, c.g, c.b);
}

} // namespace

ColorCardSwatchGridWidget::ColorCardSwatchGridWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("autoColorSwatchGrid"));
    setMouseTracking(true);
    setMinimumWidth(0);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setFixedHeight(112);
    setCursor(Qt::PointingHandCursor);
}

void ColorCardSwatchGridWidget::setStandard(algo::ColorCardStandard standard)
{
    if (m_standard == standard) {
        return;
    }
    m_standard = standard;
    update();
}

void ColorCardSwatchGridWidget::setResult(const std::optional<algo::AutoColorCalibrationResult>& result)
{
    m_result = result;
    if (!m_result.has_value() || !m_result->success) {
        m_selectedPatch = -1;
    }
    update();
}

void ColorCardSwatchGridWidget::setSelectedPatch(int patchIndex)
{
    const int next = (patchIndex >= 0 && patchIndex < 24) ? patchIndex : -1;
    if (m_selectedPatch == next) {
        return;
    }
    m_selectedPatch = next;
    update();
}

int ColorCardSwatchGridWidget::patchIndexAtPos(const QPoint& pos) const
{
    constexpr int kPad = 5;
    constexpr int kGap = 3;
    const int availW = width() - kPad * 2 - kGap * 5;
    const int availH = height() - kPad * 2 - kGap * 3;
    if (availW <= 12 || availH <= 12) {
        return -1;
    }
    const double cellW = static_cast<double>(availW) / 6.0;
    const double cellH = static_cast<double>(availH) / 4.0;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 6; ++col) {
            const QRectF r(
                kPad + col * (cellW + kGap),
                kPad + row * (cellH + kGap),
                cellW,
                cellH);
            if (r.contains(pos)) {
                return row * 6 + col;
            }
        }
    }
    return -1;
}

void ColorCardSwatchGridWidget::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // 暗色卡片容器（严格对齐云画 #242424 / #414141 规范）
    p.setPen(QPen(QColor(0x41, 0x41, 0x41), 1.0));
    p.setBrush(QColor(0x24, 0x24, 0x24));
    p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 4.0, 4.0);

    constexpr int kPad = 5;
    constexpr int kGap = 3;
    const int availW = width() - kPad * 2 - kGap * 5;
    const int availH = height() - kPad * 2 - kGap * 3;
    if (availW <= 12 || availH <= 12) {
        return;
    }
    const double cellW = static_cast<double>(availW) / 6.0;
    const double cellH = static_cast<double>(availH) / 4.0;

    const auto& specs = algo::colorCardReferenceSpecs(m_standard);
    const bool hasResult = m_result.has_value() && m_result->success;

    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 6; ++col) {
            const int idx = row * 6 + col;
            const QRectF cell(
                kPad + col * (cellW + kGap),
                kPad + row * (cellH + kGap),
                cellW,
                cellH);

            const QColor refC = toQColor(specs[static_cast<std::size_t>(idx)].refSrgb);
            const QColor corC = hasResult
                ? toQColor(m_result->patches[static_cast<std::size_t>(idx)].correctedRgb)
                : QColor(0x33, 0x33, 0x33);

            const QRectF leftHalf(cell.left(), cell.top(), cell.width() * 0.5, cell.height());
            const QRectF rightHalf(cell.left() + cell.width() * 0.5, cell.top(), cell.width() * 0.5, cell.height());

            p.setPen(Qt::NoPen);
            p.setBrush(refC);
            p.drawRect(leftHalf);
            p.setBrush(corC);
            p.drawRect(rightHalf);

            // 中缝细线
            p.setPen(QPen(QColor(0, 0, 0, 110), 1.0));
            p.drawLine(
                QPointF(cell.center().x(), cell.top() + 1.0),
                QPointF(cell.center().x(), cell.bottom() - 1.0));

            // 质量指示点
            if (hasResult) {
                const auto& ps = m_result->patches[static_cast<std::size_t>(idx)];
                QColor dotColor(0x4C, 0xD9, 0x7B);
                if (ps.saturated) {
                    dotColor = QColor(0xFF, 0x8A, 0x3D);
                } else if (ps.deltaEAfter > 4.0) {
                    dotColor = QColor(0xFF, 0x6B, 0x6B);
                } else if (ps.deltaEAfter > 2.0) {
                    dotColor = QColor(0xFF, 0xC4, 0x4D);
                }
                p.setPen(QPen(QColor(16, 16, 16, 220), 0.9));
                p.setBrush(dotColor);
                p.drawEllipse(QPointF(cell.right() - 4.0, cell.top() + 4.0), 2.3, 2.3);
            }

            // 边框与悬停/选中高亮
            const bool selected = (idx == m_selectedPatch);
            const bool hovered = (idx == m_hoverPatch);
            p.setBrush(Qt::NoBrush);
            if (selected) {
                p.setPen(QPen(QColor(0x52, 0x94, 0xE2), 2.0));
                p.drawRect(cell.adjusted(-0.5, -0.5, 0.5, 0.5));
                p.setPen(QPen(QColor(255, 255, 255, 220), 0.9));
                p.drawRect(cell.adjusted(1.0, 1.0, -1.0, -1.0));
            } else if (hovered) {
                p.setPen(QPen(QColor(0x78, 0xB4, 0xEE), 1.4));
                p.drawRect(cell);
            } else {
                p.setPen(QPen(QColor(18, 18, 18, 190), 1.0));
                p.drawRect(cell);
            }
        }
    }
}

void ColorCardSwatchGridWidget::mouseMoveEvent(QMouseEvent* event)
{
    const int idx = patchIndexAtPos(event->pos());
    if (idx != m_hoverPatch) {
        m_hoverPatch = idx;
        update();
    }
    if (idx >= 0) {
        const auto& spec = algo::colorCardReferenceSpecs(m_standard)[static_cast<std::size_t>(idx)];
        QString tip = QStringLiteral("#%1 %2 %3\n标准 RGB(%4, %5, %6)")
                          .arg(spec.index)
                          .arg(spec.code, spec.nameZh)
                          .arg(spec.refSrgb.r)
                          .arg(spec.refSrgb.g)
                          .arg(spec.refSrgb.b);
        if (m_result.has_value() && m_result->success) {
            const auto& ps = m_result->patches[static_cast<std::size_t>(idx)];
            tip += QStringLiteral("\n原始 RGB(%1, %2, %3)\n校色 RGB(%4, %5, %6)\nΔE2000: %7 → %8%9\n（点击微调该色块）")
                       .arg(ps.measuredRgb.r)
                       .arg(ps.measuredRgb.g)
                       .arg(ps.measuredRgb.b)
                       .arg(ps.correctedRgb.r)
                       .arg(ps.correctedRgb.g)
                       .arg(ps.correctedRgb.b)
                       .arg(ps.deltaEBefore, 0, 'f', 2)
                       .arg(ps.deltaEAfter, 0, 'f', 2)
                       .arg(ps.saturated ? QStringLiteral("  [过曝/死黑]") : QString());
        }
        QToolTip::showText(event->globalPosition().toPoint(), tip, this);
    } else {
        QToolTip::hideText();
    }
    QWidget::mouseMoveEvent(event);
}

void ColorCardSwatchGridWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        const int idx = patchIndexAtPos(event->pos());
        if (idx >= 0) {
            m_selectedPatch = idx;
            update();
            emit patchSelected(idx);
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void ColorCardSwatchGridWidget::leaveEvent(QEvent* event)
{
    if (m_hoverPatch != -1) {
        m_hoverPatch = -1;
        update();
    }
    QToolTip::hideText();
    QWidget::leaveEvent(event);
}

} // namespace yh::editor
