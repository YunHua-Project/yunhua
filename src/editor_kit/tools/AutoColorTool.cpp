#include "editor_kit/tools/AutoColorTool.h"

#include "document/Document.h"
#include "editor_kit/canvas/ViewportTransform.h"

#include <QFont>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace yh::editor {

namespace {

constexpr double kCardPhysicalW = 16.75;
constexpr double kCardPhysicalH = 11.25;
constexpr double kCardMargin = 0.25;
constexpr double kCardPitch = 2.75;
constexpr double kCardPatchSize = 2.50;
constexpr double kCornerHitRadiusScreen = 12.0;

QPolygonF unitCardQuad()
{
    QPolygonF q;
    q << QPointF(0.0, 0.0)
      << QPointF(kCardPhysicalW, 0.0)
      << QPointF(kCardPhysicalW, kCardPhysicalH)
      << QPointF(0.0, kCardPhysicalH);
    return q;
}

} // namespace

AutoColorTool::AutoColorTool(QObject* parent)
    : QObject(parent)
{
}

QCursor AutoColorTool::hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (m_roiMode) {
        return Qt::CrossCursor;
    }
    if (m_dragMode == DragMode::Corner) {
        return Qt::SizeAllCursor;
    }
    if (m_dragMode == DragMode::MoveQuad) {
        return Qt::ClosedHandCursor;
    }
    if (m_hasQuad && m_overlayVisible) {
        if (hitTestCornerHandle(ctx, canvasPos) >= 0) {
            return Qt::SizeAllCursor;
        }
        if (isPointInsideQuad(canvasPos)) {
            return Qt::OpenHandCursor;
        }
    }
    return Qt::ArrowCursor;
}

void AutoColorTool::onActivate(const ToolContext&)
{
    emit overlayUpdated();
}

void AutoColorTool::onDeactivate(const ToolContext&)
{
    const bool hadRoi = m_roiMode;
    m_dragMode = DragMode::None;
    m_activeCorner = -1;
    m_hoverCorner = -1;
    m_hoverInsideQuad = false;
    m_hasHover = false;
    m_roiRectCanvas = QRectF();
    if (m_roiMode) {
        m_roiMode = false;
    }
    if (hadRoi) {
        emit roiCancelled();
    }
    emit overlayUpdated();
}

void AutoColorTool::onPointerPress(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers)
{
    if (btn != Qt::LeftButton || !ctx.document || !ctx.viewportTransform) {
        return;
    }

    const QPointF clamped = clampToCanvas(ctx, canvasPos);
    m_dragStartCanvas = clamped;
    m_dragStartScreen = ctx.viewportTransform->canvasToScreen(clamped);

    if (m_roiMode) {
        m_dragMode = DragMode::RoiBox;
        m_roiRectCanvas = QRectF(clamped, clamped);
        emit overlayUpdated();
        return;
    }

    if (!m_hasQuad || !m_overlayVisible) {
        return;
    }

    const int cornerIdx = hitTestCornerHandle(ctx, canvasPos);
    if (cornerIdx >= 0) {
        m_dragMode = DragMode::Corner;
        m_activeCorner = cornerIdx;
        m_dragStartCorners = m_cornersCanvas;
        emit overlayUpdated();
        return;
    }

    if (isPointInsideQuad(canvasPos)) {
        m_dragMode = DragMode::MoveQuad;
        m_activeCorner = -1;
        m_dragStartCorners = m_cornersCanvas;
        emit overlayUpdated();
    }
}

void AutoColorTool::onPointerMove(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButtons,
    Qt::KeyboardModifiers)
{
    if (!ctx.document || !ctx.viewportTransform) {
        return;
    }
    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (m_dragMode == DragMode::RoiBox) {
        const QPointF clamped = clampToCanvas(ctx, canvasPos);
        m_roiRectCanvas = QRectF(m_dragStartCanvas, clamped).normalized();
        emit overlayUpdated();
        return;
    }

    if (m_dragMode == DragMode::Corner && m_activeCorner >= 0 && m_activeCorner < 4) {
        m_cornersCanvas[static_cast<std::size_t>(m_activeCorner)] = clampToCanvas(ctx, canvasPos);
        emit overlayUpdated();
        return;
    }

    if (m_dragMode == DragMode::MoveQuad) {
        const QPointF rawDelta = canvasPos - m_dragStartCanvas;
        const QSize sz = ctx.document->canvasSize();
        const double maxX = static_cast<double>(std::max(1, sz.width()));
        const double maxY = static_cast<double>(std::max(1, sz.height()));

        double minDx = -1e18;
        double maxDx = 1e18;
        double minDy = -1e18;
        double maxDy = 1e18;
        for (const QPointF& pt : m_dragStartCorners) {
            minDx = std::max(minDx, -pt.x());
            maxDx = std::min(maxDx, maxX - pt.x());
            minDy = std::max(minDy, -pt.y());
            maxDy = std::min(maxDy, maxY - pt.y());
        }
        const QPointF clampedDelta(
            std::clamp(rawDelta.x(), minDx, maxDx),
            std::clamp(rawDelta.y(), minDy, maxDy));
        for (std::size_t i = 0; i < 4; ++i) {
            m_cornersCanvas[i] = m_dragStartCorners[i] + clampedDelta;
        }
        emit overlayUpdated();
        return;
    }

    // 悬停态高亮角点
    const int newHoverCorner = (m_hasQuad && m_overlayVisible && !m_roiMode)
        ? hitTestCornerHandle(ctx, canvasPos)
        : -1;
    const bool newHoverInside = (m_hasQuad && m_overlayVisible && !m_roiMode && newHoverCorner < 0)
        ? isPointInsideQuad(canvasPos)
        : false;
    if (newHoverCorner != m_hoverCorner || newHoverInside != m_hoverInsideQuad || m_roiMode) {
        m_hoverCorner = newHoverCorner;
        m_hoverInsideQuad = newHoverInside;
        emit overlayUpdated();
    }
}

void AutoColorTool::onPointerRelease(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers)
{
    if (btn != Qt::LeftButton || m_dragMode == DragMode::None) {
        return;
    }

    const DragMode finishedMode = m_dragMode;
    m_dragMode = DragMode::None;
    m_activeCorner = -1;

    if (finishedMode == DragMode::RoiBox) {
        const QRect roiInt = m_roiRectCanvas.toAlignedRect();
        m_roiRectCanvas = QRectF();
        if (roiInt.width() >= 24 && roiInt.height() >= 24) {
            m_roiMode = false;
            emit overlayUpdated();
            emit roiSelected(roiInt);
        } else {
            emit overlayUpdated();
        }
        return;
    }

    const QPointF endScreen = ctx.viewportTransform
        ? ctx.viewportTransform->canvasToScreen(clampToCanvas(ctx, canvasPos))
        : m_dragStartScreen;
    const double movedScreenPx = std::hypot(
        endScreen.x() - m_dragStartScreen.x(),
        endScreen.y() - m_dragStartScreen.y());

    if (finishedMode == DragMode::MoveQuad && movedScreenPx < 4.0) {
        // 轻点色卡内部某个色块：恢复起始坐标并定位选中该色块，方便用户直接微调
        m_cornersCanvas = m_dragStartCorners;
        const int hitPatch = hitTestPatchIndex(canvasPos);
        if (hitPatch >= 0) {
            m_selectedPatchIndex = hitPatch;
            emit overlayUpdated();
            emit patchClicked(hitPatch);
            return;
        }
        emit overlayUpdated();
        return;
    }

    if (finishedMode == DragMode::Corner || finishedMode == DragMode::MoveQuad) {
        emit overlayUpdated();
        if (movedScreenPx >= 1.5) {
            emit cornersChanged(m_cornersCanvas);
        }
    }
}

bool AutoColorTool::onKeyPress(const ToolContext&, QKeyEvent* event)
{
    if (!event) {
        return false;
    }
    if (event->key() == Qt::Key_Escape) {
        if (m_dragMode == DragMode::Corner || m_dragMode == DragMode::MoveQuad) {
            m_cornersCanvas = m_dragStartCorners;
            m_dragMode = DragMode::None;
            m_activeCorner = -1;
            emit overlayUpdated();
            return true;
        }
        if (m_roiMode) {
            m_roiMode = false;
            m_dragMode = DragMode::None;
            m_roiRectCanvas = QRectF();
            emit overlayUpdated();
            emit roiCancelled();
            return true;
        }
    }
    return false;
}

void AutoColorTool::paintOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (!ctx.document || !ctx.viewportTransform) {
        return;
    }

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    auto toScreen = [&](const QPointF& cPt) -> QPointF {
        return ctx.viewportTransform->canvasToScreen(cPt);
    };

    // 1. 绘制检测/微调后的 4x6 24 色卡透视网格与 24 色块安全采样框
    if (m_overlayVisible && m_hasQuad) {
        QPolygonF vpQuad;
        vpQuad.reserve(4);
        for (int i = 0; i < 4; ++i) {
            vpQuad.push_back(toScreen(m_cornersCanvas[static_cast<std::size_t>(i)]));
        }

        QTransform cardToVp;
        const bool validH = QTransform::quadToQuad(unitCardQuad(), vpQuad, cardToVp);

        // 双对比度外框（深底描边 + 云画主题蓝线）
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(0, 0, 0, 200), 3.0));
        painter.drawPolygon(vpQuad);
        painter.setPen(QPen(QColor(0x52, 0x94, 0xE2, 238), 1.6));
        painter.drawPolygon(vpQuad);

        if (validH) {
            // 6 列 x 4 行间隙虚线
            painter.setPen(QPen(QColor(255, 255, 255, 105), 1.0, Qt::DashLine));
            for (int c = 1; c < 6; ++c) {
                const double gx = 0.125 + c * kCardPitch;
                painter.drawLine(cardToVp.map(QPointF(gx, 0.0)), cardToVp.map(QPointF(gx, kCardPhysicalH)));
            }
            for (int r = 1; r < 4; ++r) {
                const double gy = 0.125 + r * kCardPitch;
                painter.drawLine(cardToVp.map(QPointF(0.0, gy)), cardToVp.map(QPointF(kCardPhysicalW, gy)));
            }

            // 24 个中央 50% 安全采样区（按 ΔE2000 绿/黄/红/过曝橙着色）
            for (int row = 0; row < 4; ++row) {
                for (int col = 0; col < 6; ++col) {
                    const int idx = row * 6 + col;
                    const double x0 = kCardMargin + col * kCardPitch + kCardPatchSize * 0.25;
                    const double x1 = kCardMargin + col * kCardPitch + kCardPatchSize * 0.75;
                    const double y0 = kCardMargin + row * kCardPitch + kCardPatchSize * 0.25;
                    const double y1 = kCardMargin + row * kCardPitch + kCardPatchSize * 0.75;

                    QPolygonF samplePoly;
                    samplePoly << cardToVp.map(QPointF(x0, y0))
                               << cardToVp.map(QPointF(x1, y0))
                               << cardToVp.map(QPointF(x1, y1))
                               << cardToVp.map(QPointF(x0, y1));

                    QColor patchColor(0x52, 0x94, 0xE2, 225);
                    if (m_hasDiagnostics) {
                        const double de = m_patchDeltaE[static_cast<std::size_t>(idx)];
                        if (m_patchSaturated[static_cast<std::size_t>(idx)]) {
                            patchColor = QColor(0xFF, 0x8A, 0x3D, 235);
                        } else if (de <= 2.0) {
                            patchColor = QColor(0x4C, 0xD9, 0x7B, 235);
                        } else if (de <= 4.0) {
                            patchColor = QColor(0xFF, 0xC4, 0x4D, 235);
                        } else {
                            patchColor = QColor(0xFF, 0x6B, 0x6B, 235);
                        }
                    }

                    const bool isSelected = (idx == m_selectedPatchIndex);
                    painter.setBrush(Qt::NoBrush);
                    painter.setPen(QPen(QColor(0, 0, 0, 175), isSelected ? 3.2 : 2.1));
                    painter.drawPolygon(samplePoly);
                    painter.setPen(QPen(isSelected ? QColor(0xFF, 0xFF, 0xFF, 245) : patchColor, isSelected ? 1.8 : 1.2));
                    painter.drawPolygon(samplePoly);
                }
            }
        }

        // 4 个方向角点与拖拽手柄（A1 暗肤 / F1 蓝绿 / F4 黑 / A4 白）
        static constexpr std::array<const char*, 4> kCornerTags = {
            "A1 暗肤",
            "F1 蓝绿",
            "F4 黑",
            "A4 白",
        };
        const std::array<QColor, 4> cornerColors = {
            QColor(0xE8, 0x9B, 0x4C),
            QColor(0x4C, 0xD9, 0x7B),
            QColor(0x98, 0xA0, 0xAE),
            QColor(0xEE, 0xF1, 0xF6),
        };

        QFont badgeFont(QStringLiteral("Microsoft YaHei UI"));
        badgeFont.setPixelSize(10);
        badgeFont.setWeight(QFont::DemiBold);
        painter.setFont(badgeFont);
        const QFontMetrics fm(badgeFont);

        const QPointF center = (vpQuad[0] + vpQuad[1] + vpQuad[2] + vpQuad[3]) * 0.25;
        for (int i = 0; i < 4; ++i) {
            const QPointF pt = vpQuad[i];
            const bool active = (m_activeCorner == i);
            const bool hovered = (m_hoverCorner == i);
            const qreal radius = active ? 7.0 : (hovered ? 6.4 : 5.2);

            painter.setPen(QPen(QColor(18, 20, 24, 235), 2.4));
            painter.setBrush(active ? QColor(0x52, 0x94, 0xE2) : cornerColors[static_cast<std::size_t>(i)]);
            painter.drawEllipse(pt, radius, radius);

            painter.setPen(QPen(Qt::white, 1.2));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(pt, radius, radius);

            QPointF dir = pt - center;
            const double len = std::hypot(dir.x(), dir.y());
            if (len > 1e-3) {
                dir /= len;
            } else {
                dir = QPointF(0.0, -1.0);
            }
            const QString tag = QString::fromUtf8(kCornerTags[static_cast<std::size_t>(i)]);
            const int tw = fm.horizontalAdvance(tag) + 10;
            const int th = 16;
            const QPointF tagCenter = pt + dir * 20.0;
            const QRectF pill(tagCenter.x() - tw * 0.5, tagCenter.y() - th * 0.5, tw, th);
            painter.setPen(QPen(cornerColors[static_cast<std::size_t>(i)], 1.0));
            painter.setBrush(QColor(32, 34, 38, 228));
            painter.drawRoundedRect(pill, 3.0, 3.0);
            painter.setPen(QColor(238, 240, 244));
            painter.drawText(pill, Qt::AlignCenter, tag);
        }
    }

    // 2. 绘制「框选色卡区域」ROI 交互虚线框与实时尺寸胶囊
    if (m_roiMode) {
        if (m_dragMode == DragMode::RoiBox && !m_roiRectCanvas.isEmpty()) {
            const QPointF p0 = toScreen(m_roiRectCanvas.topLeft());
            const QPointF p1 = toScreen(m_roiRectCanvas.bottomRight());
            const QRectF roiVp = QRectF(p0, p1).normalized();

            painter.setPen(QPen(QColor(0, 0, 0, 190), 3.0));
            painter.setBrush(QColor(0x52, 0x94, 0xE2, 36));
            painter.drawRect(roiVp);

            painter.setPen(QPen(QColor(0x52, 0x94, 0xE2, 245), 1.5, Qt::DashLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(roiVp);

            const QString sizeText = QStringLiteral("色卡检测区域 %1 × %2 px")
                                         .arg(static_cast<int>(std::lround(m_roiRectCanvas.width())))
                                         .arg(static_cast<int>(std::lround(m_roiRectCanvas.height())));
            QFont hudFont(QStringLiteral("Microsoft YaHei UI"));
            hudFont.setPixelSize(11);
            hudFont.setWeight(QFont::DemiBold);
            painter.setFont(hudFont);
            const QFontMetrics fm(hudFont);
            const int tw = fm.horizontalAdvance(sizeText) + 14;
            const QRectF hudRect(roiVp.left(), std::max(8.0, roiVp.top() - 24.0), tw, 20.0);
            painter.setPen(QPen(QColor(0x52, 0x94, 0xE2), 1.0));
            painter.setBrush(QColor(30, 34, 40, 232));
            painter.drawRoundedRect(hudRect, 4.0, 4.0);
            painter.setPen(Qt::white);
            painter.drawText(hudRect, Qt::AlignCenter, sizeText);
        } else if (m_hasHover) {
            const QPointF cursorVp = toScreen(m_hoverCanvasPos);
            const QString hint = QStringLiteral("按住左键框选 24 色卡区域（Esc 取消）");
            QFont hudFont(QStringLiteral("Microsoft YaHei UI"));
            hudFont.setPixelSize(11);
            painter.setFont(hudFont);
            const QFontMetrics fm(hudFont);
            const int tw = fm.horizontalAdvance(hint) + 14;
            const QRectF pill(cursorVp.x() + 14.0, cursorVp.y() + 14.0, tw, 20.0);
            painter.setPen(QPen(QColor(0x52, 0x94, 0xE2, 210), 1.0));
            painter.setBrush(QColor(30, 34, 40, 224));
            painter.drawRoundedRect(pill, 4.0, 4.0);
            painter.setPen(QColor(238, 240, 244));
            painter.drawText(pill, Qt::AlignCenter, hint);
        }
    }

    painter.restore();
}

void AutoColorTool::setQuad(const std::array<QPointF, 4>& cornersCanvas)
{
    m_cornersCanvas = cornersCanvas;
    m_hasQuad = true;
    emit overlayUpdated();
}

void AutoColorTool::clearQuad()
{
    m_hasQuad = false;
    m_hasDiagnostics = false;
    m_selectedPatchIndex = -1;
    m_activeCorner = -1;
    m_hoverCorner = -1;
    m_hoverInsideQuad = false;
    m_dragMode = DragMode::None;
    emit overlayUpdated();
}

void AutoColorTool::setPatchDiagnostics(
    const std::array<double, 24>& deltaEAfter,
    const std::array<bool, 24>& saturated)
{
    m_patchDeltaE = deltaEAfter;
    m_patchSaturated = saturated;
    m_hasDiagnostics = true;
    emit overlayUpdated();
}

void AutoColorTool::clearPatchDiagnostics()
{
    m_hasDiagnostics = false;
    emit overlayUpdated();
}

void AutoColorTool::setSelectedPatchIndex(int patchIndex)
{
    const int clamped = (patchIndex >= 0 && patchIndex < 24) ? patchIndex : -1;
    if (m_selectedPatchIndex == clamped) {
        return;
    }
    m_selectedPatchIndex = clamped;
    emit overlayUpdated();
}

void AutoColorTool::setOverlayVisible(bool visible)
{
    if (m_overlayVisible == visible) {
        return;
    }
    m_overlayVisible = visible;
    emit overlayUpdated();
}

void AutoColorTool::setRoiMode(bool enabled)
{
    if (m_roiMode == enabled) {
        return;
    }
    m_roiMode = enabled;
    if (!m_roiMode) {
        if (m_dragMode == DragMode::RoiBox) {
            m_dragMode = DragMode::None;
        }
        m_roiRectCanvas = QRectF();
    }
    emit overlayUpdated();
}

int AutoColorTool::hitTestCornerHandle(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (!m_hasQuad || !ctx.viewportTransform) {
        return -1;
    }
    const QPointF cursorScreen = ctx.viewportTransform->canvasToScreen(canvasPos);
    int bestIdx = -1;
    double bestDist = kCornerHitRadiusScreen;
    for (int i = 0; i < 4; ++i) {
        const QPointF cornerScreen = ctx.viewportTransform->canvasToScreen(m_cornersCanvas[static_cast<std::size_t>(i)]);
        const double d = std::hypot(cursorScreen.x() - cornerScreen.x(), cursorScreen.y() - cornerScreen.y());
        if (d <= bestDist) {
            bestDist = d;
            bestIdx = i;
        }
    }
    return bestIdx;
}

bool AutoColorTool::isPointInsideQuad(const QPointF& canvasPos) const
{
    if (!m_hasQuad) {
        return false;
    }
    QPolygonF poly;
    poly.reserve(4);
    for (const QPointF& pt : m_cornersCanvas) {
        poly.push_back(pt);
    }
    return poly.containsPoint(canvasPos, Qt::OddEvenFill);
}

int AutoColorTool::hitTestPatchIndex(const QPointF& canvasPos) const
{
    if (!m_hasQuad) {
        return -1;
    }
    QPolygonF canvasQuad;
    canvasQuad.reserve(4);
    for (const QPointF& pt : m_cornersCanvas) {
        canvasQuad.push_back(pt);
    }
    QTransform canvasToCard;
    if (!QTransform::quadToQuad(canvasQuad, unitCardQuad(), canvasToCard)) {
        return -1;
    }
    const QPointF cardPt = canvasToCard.map(canvasPos);
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 6; ++col) {
            const double x0 = kCardMargin + col * kCardPitch;
            const double y0 = kCardMargin + row * kCardPitch;
            if (cardPt.x() >= x0 && cardPt.x() <= x0 + kCardPatchSize
                && cardPt.y() >= y0 && cardPt.y() <= y0 + kCardPatchSize) {
                return row * 6 + col;
            }
        }
    }
    return -1;
}

QPointF AutoColorTool::clampToCanvas(const ToolContext& ctx, const QPointF& pt)
{
    if (!ctx.document) {
        return pt;
    }
    const QSize sz = ctx.document->canvasSize();
    return QPointF(
        std::clamp(pt.x(), 0.0, static_cast<double>(std::max(1, sz.width()))),
        std::clamp(pt.y(), 0.0, static_cast<double>(std::max(1, sz.height()))));
}

} // namespace yh::editor
