#include "editor_kit/widgets/ReferenceColorCardDialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QPushButton>
#include <QResizeEvent>
#include <QTransform>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yh::editor {

namespace {

constexpr double kCardPhysicalW = 16.75;
constexpr double kCardPhysicalH = 11.25;
constexpr double kCardMargin = 0.25;
constexpr double kCardPitch = 2.75;
constexpr double kCardPatchSize = 2.50;
constexpr double kCornerHitRadiusPx = 12.0;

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

// 弹窗内交互式参考色卡画布（支持缩放/平移、4 角点拖拽、整体平移与框选色卡 ROI）
class ReferenceColorCardCanvasWidget final : public QWidget {
    Q_OBJECT

public:
    explicit ReferenceColorCardCanvasWidget(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("refColorCardCanvasWidget"));
        setMinimumSize(520, 420);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
    }

    void setDisplayImage(const QImage& previewImage, const QSize& fullImageSize)
    {
        m_previewImage = previewImage;
        m_fullImageSize = fullImageSize;
        fitToView();
    }

    void fitToView()
    {
        if (!m_fullImageSize.isValid() || m_fullImageSize.isEmpty() || width() <= 24 || height() <= 24) {
            m_zoom = 1.0;
            m_pan = QPointF(0.0, 0.0);
            update();
            emit zoomChanged(100);
            return;
        }
        const double pad = 24.0;
        const double availW = std::max(32.0, static_cast<double>(width()) - pad * 2.0);
        const double availH = std::max(32.0, static_cast<double>(height()) - pad * 2.0);
        m_zoom = std::clamp(
            std::min(availW / static_cast<double>(m_fullImageSize.width()),
                     availH / static_cast<double>(m_fullImageSize.height())),
            0.05,
            16.0);
        m_pan = QPointF(0.0, 0.0);
        update();
        emit zoomChanged(static_cast<int>(std::lround(m_zoom * 100.0)));
    }

    void setQuad(const std::array<QPointF, 4>& cornersImg)
    {
        m_cornersImg = cornersImg;
        m_hasQuad = true;
        update();
    }

    void clearQuad()
    {
        m_hasQuad = false;
        m_hasDiagnostics = false;
        m_activeCorner = -1;
        m_hoverCorner = -1;
        update();
    }

    void setPatchDiagnostics(const std::array<double, 24>& deltaE, const std::array<bool, 24>& saturated)
    {
        m_patchDeltaE = deltaE;
        m_patchSaturated = saturated;
        m_hasDiagnostics = true;
        update();
    }

    void setOverlayVisible(bool visible)
    {
        m_overlayVisible = visible;
        update();
    }

    void setRoiMode(bool enabled)
    {
        m_roiMode = enabled;
        if (!m_roiMode && m_dragMode == DragMode::RoiBox) {
            m_dragMode = DragMode::None;
            m_roiRectImg = QRectF();
        }
        updateCursorShape();
        update();
    }

signals:
    void cornersChanged(const std::array<QPointF, 4>& cornersImg);
    void roiSelected(const QRect& roiImg);
    void roiCancelled();
    void zoomChanged(int zoomPercent);

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        if (!m_userAdjustedZoom) {
            fitToView();
        }
    }

    void wheelEvent(QWheelEvent* event) override
    {
        if (!m_fullImageSize.isValid() || m_fullImageSize.isEmpty()) {
            return;
        }
        const int deltaY = event->angleDelta().y();
        if (deltaY == 0) {
            return;
        }
        const QPointF cursorPos = event->position();
        const QPointF imgBefore = screenToImage(cursorPos);
        const double factor = (deltaY > 0) ? 1.18 : (1.0 / 1.18);
        m_zoom = std::clamp(m_zoom * factor, 0.05, 16.0);
        m_userAdjustedZoom = true;

        const QPointF screenAfter = imageToScreen(imgBefore);
        m_pan += (cursorPos - screenAfter);
        update();
        emit zoomChanged(static_cast<int>(std::lround(m_zoom * 100.0)));
        event->accept();
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Escape) {
            if (m_dragMode == DragMode::Corner || m_dragMode == DragMode::MoveQuad) {
                m_cornersImg = m_dragStartCorners;
                m_dragMode = DragMode::None;
                m_activeCorner = -1;
                update();
                event->accept();
                return;
            }
            if (m_roiMode) {
                m_roiMode = false;
                m_dragMode = DragMode::None;
                m_roiRectImg = QRectF();
                updateCursorShape();
                update();
                emit roiCancelled();
                event->accept();
                return;
            }
        }
        QWidget::keyPressEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (!m_fullImageSize.isValid() || m_fullImageSize.isEmpty()) {
            return;
        }
        setFocus();

        if (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton) {
            m_dragMode = DragMode::Pan;
            m_panStartScreen = event->position();
            m_panOrigin = m_pan;
            setCursor(Qt::ClosedHandCursor);
            event->accept();
            return;
        }

        if (event->button() != Qt::LeftButton) {
            return;
        }

        const QPointF screenPos = event->position();
        const QPointF imgPos = clampToImage(screenToImage(screenPos));
        m_dragStartImg = imgPos;
        m_dragStartScreen = screenPos;

        if (m_roiMode) {
            m_dragMode = DragMode::RoiBox;
            m_roiRectImg = QRectF(imgPos, imgPos);
            update();
            event->accept();
            return;
        }

        if (m_hasQuad && m_overlayVisible) {
            const int cornerIdx = hitTestCorner(screenPos);
            if (cornerIdx >= 0) {
                m_dragMode = DragMode::Corner;
                m_activeCorner = cornerIdx;
                m_dragStartCorners = m_cornersImg;
                updateCursorShape();
                update();
                event->accept();
                return;
            }
            if (isInsideQuad(screenToImage(screenPos))) {
                m_dragMode = DragMode::MoveQuad;
                m_activeCorner = -1;
                m_dragStartCorners = m_cornersImg;
                updateCursorShape();
                update();
                event->accept();
                return;
            }
        }

        // 空白处左键也可平移查看高分辨率参考图
        m_dragMode = DragMode::Pan;
        m_panStartScreen = screenPos;
        m_panOrigin = m_pan;
        setCursor(Qt::ClosedHandCursor);
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        const QPointF screenPos = event->position();
        m_hasHover = true;
        m_hoverScreenPos = screenPos;

        if (m_dragMode == DragMode::Pan) {
            m_pan = m_panOrigin + (screenPos - m_panStartScreen);
            m_userAdjustedZoom = true;
            update();
            event->accept();
            return;
        }

        if (m_dragMode == DragMode::RoiBox) {
            const QPointF imgPos = clampToImage(screenToImage(screenPos));
            m_roiRectImg = QRectF(m_dragStartImg, imgPos).normalized();
            update();
            event->accept();
            return;
        }

        if (m_dragMode == DragMode::Corner && m_activeCorner >= 0 && m_activeCorner < 4) {
            m_cornersImg[static_cast<std::size_t>(m_activeCorner)] = clampToImage(screenToImage(screenPos));
            update();
            event->accept();
            return;
        }

        if (m_dragMode == DragMode::MoveQuad) {
            const QPointF rawDelta = screenToImage(screenPos) - m_dragStartImg;
            const double maxX = static_cast<double>(std::max(1, m_fullImageSize.width()));
            const double maxY = static_cast<double>(std::max(1, m_fullImageSize.height()));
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
                m_cornersImg[i] = m_dragStartCorners[i] + clampedDelta;
            }
            update();
            event->accept();
            return;
        }

        const int nextHover = (m_hasQuad && m_overlayVisible && !m_roiMode) ? hitTestCorner(screenPos) : -1;
        const bool nextInside = (m_hasQuad && m_overlayVisible && !m_roiMode && nextHover < 0)
            ? isInsideQuad(screenToImage(screenPos))
            : false;
        if (nextHover != m_hoverCorner || nextInside != m_hoverInsideQuad || m_roiMode) {
            m_hoverCorner = nextHover;
            m_hoverInsideQuad = nextInside;
            updateCursorShape();
            update();
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (m_dragMode == DragMode::None) {
            return;
        }
        const DragMode finished = m_dragMode;
        m_dragMode = DragMode::None;
        m_activeCorner = -1;
        updateCursorShape();

        if (finished == DragMode::RoiBox) {
            const QRect roi = m_roiRectImg.toAlignedRect();
            m_roiRectImg = QRectF();
            if (roi.width() >= 24 && roi.height() >= 24) {
                m_roiMode = false;
                updateCursorShape();
                update();
                emit roiSelected(roi);
            } else {
                update();
            }
            event->accept();
            return;
        }

        if (finished == DragMode::Corner || finished == DragMode::MoveQuad) {
            const double moved = std::hypot(
                event->position().x() - m_dragStartScreen.x(),
                event->position().y() - m_dragStartScreen.y());
            update();
            if (moved >= 1.5) {
                emit cornersChanged(m_cornersImg);
            }
            event->accept();
            return;
        }
    }

    void leaveEvent(QEvent* event) override
    {
        m_hasHover = false;
        if (m_hoverCorner != -1 || m_hoverInsideQuad) {
            m_hoverCorner = -1;
            m_hoverInsideQuad = false;
            update();
        }
        QWidget::leaveEvent(event);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(0x1E, 0x1E, 0x1E));
        p.setPen(QColor(0x45, 0x45, 0x45));
        p.drawRect(rect().adjusted(0, 0, -1, -1));

        if (m_previewImage.isNull() || !m_fullImageSize.isValid() || m_fullImageSize.isEmpty()) {
            p.setPen(QColor(0x88, 0x88, 0x88));
            p.drawText(rect(), Qt::AlignCenter, QStringLiteral("无法显示参考色卡图像"));
            return;
        }

        p.save();
        p.setClipRect(rect().adjusted(1, 1, -1, -1));
        const QRectF dstRect = imageDisplayRect();
        p.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 3.0);
        p.drawImage(dstRect, m_previewImage);

        // 细边框突出参考图范围
        p.setPen(QPen(QColor(255, 255, 255, 42), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRect(dstRect);

        p.setRenderHint(QPainter::Antialiasing, true);

        // 1. 绘制 24 色卡 4x6 透视网格与角点手柄
        if (m_overlayVisible && m_hasQuad) {
            QPolygonF vpQuad;
            vpQuad.reserve(4);
            for (int i = 0; i < 4; ++i) {
                vpQuad.push_back(imageToScreen(m_cornersImg[static_cast<std::size_t>(i)]));
            }

            QTransform cardToVp;
            const bool validH = QTransform::quadToQuad(unitCardQuad(), vpQuad, cardToVp);

            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(0, 0, 0, 200), 3.0));
            p.drawPolygon(vpQuad);
            p.setPen(QPen(QColor(0x52, 0x94, 0xE2, 240), 1.6));
            p.drawPolygon(vpQuad);

            if (validH) {
                p.setPen(QPen(QColor(255, 255, 255, 110), 1.0, Qt::DashLine));
                for (int c = 1; c < 6; ++c) {
                    const double gx = 0.125 + c * kCardPitch;
                    p.drawLine(cardToVp.map(QPointF(gx, 0.0)), cardToVp.map(QPointF(gx, kCardPhysicalH)));
                }
                for (int r = 1; r < 4; ++r) {
                    const double gy = 0.125 + r * kCardPitch;
                    p.drawLine(cardToVp.map(QPointF(0.0, gy)), cardToVp.map(QPointF(kCardPhysicalW, gy)));
                }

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
                        p.setPen(QPen(QColor(0, 0, 0, 170), 2.1));
                        p.drawPolygon(samplePoly);
                        p.setPen(QPen(patchColor, 1.2));
                        p.drawPolygon(samplePoly);
                    }
                }
            }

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
            p.setFont(badgeFont);
            const QFontMetrics fm(badgeFont);

            const QPointF center = (vpQuad[0] + vpQuad[1] + vpQuad[2] + vpQuad[3]) * 0.25;
            for (int i = 0; i < 4; ++i) {
                const QPointF pt = vpQuad[i];
                const bool active = (m_activeCorner == i);
                const bool hovered = (m_hoverCorner == i);
                const qreal radius = active ? 7.0 : (hovered ? 6.4 : 5.2);

                p.setPen(QPen(QColor(18, 20, 24, 235), 2.4));
                p.setBrush(active ? QColor(0x52, 0x94, 0xE2) : cornerColors[static_cast<std::size_t>(i)]);
                p.drawEllipse(pt, radius, radius);

                p.setPen(QPen(Qt::white, 1.2));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(pt, radius, radius);

                QPointF dir = pt - center;
                const double len = std::hypot(dir.x(), dir.y());
                dir = (len > 1e-3) ? (dir / len) : QPointF(0.0, -1.0);

                const QString tag = QString::fromUtf8(kCornerTags[static_cast<std::size_t>(i)]);
                const int tw = fm.horizontalAdvance(tag) + 10;
                const int th = 16;
                const QPointF tagCenter = pt + dir * 20.0;
                const QRectF pill(tagCenter.x() - tw * 0.5, tagCenter.y() - th * 0.5, tw, th);
                p.setPen(QPen(cornerColors[static_cast<std::size_t>(i)], 1.0));
                p.setBrush(QColor(32, 34, 38, 228));
                p.drawRoundedRect(pill, 3.0, 3.0);
                p.setPen(QColor(238, 240, 244));
                p.drawText(pill, Qt::AlignCenter, tag);
            }
        }

        // 2. 绘制「框选色卡」ROI 拖拽选框与引导胶囊
        if (m_roiMode) {
            if (m_dragMode == DragMode::RoiBox && !m_roiRectImg.isEmpty()) {
                const QRectF roiVp = QRectF(
                    imageToScreen(m_roiRectImg.topLeft()),
                    imageToScreen(m_roiRectImg.bottomRight())).normalized();

                p.setPen(QPen(QColor(0, 0, 0, 190), 3.0));
                p.setBrush(QColor(0x52, 0x94, 0xE2, 36));
                p.drawRect(roiVp);

                p.setPen(QPen(QColor(0x52, 0x94, 0xE2, 245), 1.5, Qt::DashLine));
                p.setBrush(Qt::NoBrush);
                p.drawRect(roiVp);

                const QString sizeText = QStringLiteral("色卡检测区域 %1 × %2 px")
                                             .arg(static_cast<int>(std::lround(m_roiRectImg.width())))
                                             .arg(static_cast<int>(std::lround(m_roiRectImg.height())));
                QFont hudFont(QStringLiteral("Microsoft YaHei UI"));
                hudFont.setPixelSize(11);
                hudFont.setWeight(QFont::DemiBold);
                p.setFont(hudFont);
                const QFontMetrics fm(hudFont);
                const int tw = fm.horizontalAdvance(sizeText) + 14;
                const QRectF hudRect(roiVp.left(), std::max(8.0, roiVp.top() - 24.0), tw, 20.0);
                p.setPen(QPen(QColor(0x52, 0x94, 0xE2), 1.0));
                p.setBrush(QColor(30, 34, 40, 232));
                p.drawRoundedRect(hudRect, 4.0, 4.0);
                p.setPen(Qt::white);
                p.drawText(hudRect, Qt::AlignCenter, sizeText);
            } else if (m_hasHover) {
                const QString hint = QStringLiteral("按住左键框选参考图中的 24 色卡区域（Esc 取消）");
                QFont hudFont(QStringLiteral("Microsoft YaHei UI"));
                hudFont.setPixelSize(11);
                p.setFont(hudFont);
                const QFontMetrics fm(hudFont);
                const int tw = fm.horizontalAdvance(hint) + 14;
                const double px = std::min(m_hoverScreenPos.x() + 14.0, std::max(8.0, static_cast<double>(width()) - tw - 8.0));
                const double py = std::min(m_hoverScreenPos.y() + 14.0, std::max(8.0, static_cast<double>(height()) - 28.0));
                const QRectF pill(px, py, tw, 20.0);
                p.setPen(QPen(QColor(0x52, 0x94, 0xE2, 210), 1.0));
                p.setBrush(QColor(30, 34, 40, 224));
                p.drawRoundedRect(pill, 4.0, 4.0);
                p.setPen(QColor(238, 240, 244));
                p.drawText(pill, Qt::AlignCenter, hint);
            }
        }

        p.restore();
    }

private:
    enum class DragMode {
        None = 0,
        Corner,
        MoveQuad,
        RoiBox,
        Pan,
    };

    QRectF imageDisplayRect() const noexcept
    {
        const double dw = static_cast<double>(m_fullImageSize.width()) * m_zoom;
        const double dh = static_cast<double>(m_fullImageSize.height()) * m_zoom;
        const double cx = static_cast<double>(width()) * 0.5 + m_pan.x();
        const double cy = static_cast<double>(height()) * 0.5 + m_pan.y();
        return QRectF(cx - dw * 0.5, cy - dh * 0.5, dw, dh);
    }

    QPointF imageToScreen(const QPointF& imgPt) const noexcept
    {
        const QRectF r = imageDisplayRect();
        return QPointF(r.left() + imgPt.x() * m_zoom, r.top() + imgPt.y() * m_zoom);
    }

    QPointF screenToImage(const QPointF& screenPt) const noexcept
    {
        const QRectF r = imageDisplayRect();
        const double inv = (m_zoom > 1e-6) ? (1.0 / m_zoom) : 1.0;
        return QPointF((screenPt.x() - r.left()) * inv, (screenPt.y() - r.top()) * inv);
    }

    QPointF clampToImage(const QPointF& imgPt) const noexcept
    {
        return QPointF(
            std::clamp(imgPt.x(), 0.0, static_cast<double>(std::max(1, m_fullImageSize.width()))),
            std::clamp(imgPt.y(), 0.0, static_cast<double>(std::max(1, m_fullImageSize.height()))));
    }

    int hitTestCorner(const QPointF& screenPos) const
    {
        if (!m_hasQuad) {
            return -1;
        }
        int best = -1;
        double bestDist = kCornerHitRadiusPx;
        for (int i = 0; i < 4; ++i) {
            const QPointF cp = imageToScreen(m_cornersImg[static_cast<std::size_t>(i)]);
            const double d = std::hypot(screenPos.x() - cp.x(), screenPos.y() - cp.y());
            if (d <= bestDist) {
                bestDist = d;
                best = i;
            }
        }
        return best;
    }

    bool isInsideQuad(const QPointF& imgPos) const
    {
        if (!m_hasQuad) {
            return false;
        }
        QPolygonF poly;
        poly.reserve(4);
        for (const QPointF& pt : m_cornersImg) {
            poly.push_back(pt);
        }
        return poly.containsPoint(imgPos, Qt::OddEvenFill);
    }

    void updateCursorShape()
    {
        if (m_roiMode) {
            setCursor(Qt::CrossCursor);
        } else if (m_dragMode == DragMode::Corner || m_hoverCorner >= 0) {
            setCursor(Qt::SizeAllCursor);
        } else if (m_dragMode == DragMode::MoveQuad || m_dragMode == DragMode::Pan) {
            setCursor(Qt::ClosedHandCursor);
        } else if (m_hoverInsideQuad) {
            setCursor(Qt::OpenHandCursor);
        } else {
            setCursor(Qt::ArrowCursor);
        }
    }

    QImage m_previewImage;
    QSize m_fullImageSize;
    double m_zoom = 1.0;
    QPointF m_pan{0.0, 0.0};
    bool m_userAdjustedZoom = false;

    bool m_hasQuad = false;
    bool m_overlayVisible = true;
    std::array<QPointF, 4> m_cornersImg{};
    bool m_hasDiagnostics = false;
    std::array<double, 24> m_patchDeltaE{};
    std::array<bool, 24> m_patchSaturated{};

    bool m_roiMode = false;
    DragMode m_dragMode = DragMode::None;
    int m_activeCorner = -1;
    int m_hoverCorner = -1;
    bool m_hoverInsideQuad = false;
    bool m_hasHover = false;
    QPointF m_hoverScreenPos{0.0, 0.0};
    QPointF m_dragStartImg{0.0, 0.0};
    QPointF m_dragStartScreen{0.0, 0.0};
    QPointF m_panStartScreen{0.0, 0.0};
    QPointF m_panOrigin{0.0, 0.0};
    std::array<QPointF, 4> m_dragStartCorners{};
    QRectF m_roiRectImg;
};

ReferenceColorCardDialog::ReferenceColorCardDialog(
    const QString& imageTitle,
    const QSize& fullImageSize,
    std::shared_ptr<const core::PaintDevice> referenceDevice,
    const algo::AutoColorCalibrationOptions& initialOptions,
    QWidget* parent)
    : QDialog(parent)
    , m_imageTitle(imageTitle)
    , m_fullImageSize(fullImageSize)
    , m_referenceDevice(std::move(referenceDevice))
    , m_options(initialOptions)
{
    setObjectName(QStringLiteral("referenceColorCardDialog"));
    setWindowTitle(QStringLiteral("参考色卡图自动校色"));
    setMinimumSize(760, 540);
    resize(980, 680);

    setStyleSheet(QStringLiteral(R"(
        QDialog#referenceColorCardDialog {
            background-color: #2B2B2B;
            color: #DCDCDC;
        }
        QLabel {
            color: #DCDCDC;
            font-size: 12px;
            background: transparent;
        }
        QCheckBox {
            color: #CCCCCC;
            font-size: 12px;
            spacing: 6px;
        }
        QComboBox {
            background-color: #242424;
            color: #DCDCDC;
            border: 1px solid #4C4C4C;
            border-radius: 4px;
            padding: 4px 8px;
            font-size: 12px;
        }
        QPushButton[role="dialogPrimary"] {
            background-color: #3E5A78;
            color: #EFEFEF;
            border: 1px solid #527CA8;
            border-radius: 4px;
            padding: 6px 10px;
            font-size: 12px;
        }
        QPushButton[role="dialogPrimary"]:hover {
            background-color: #496B8F;
        }
        QPushButton[role="dialogPrimary"]:disabled {
            background-color: #323942;
            color: #777F88;
            border-color: #3F4750;
        }
        QPushButton[role="dialogSecondary"] {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 4px;
            padding: 5px 8px;
            font-size: 12px;
        }
        QPushButton[role="dialogSecondary"]:hover {
            background-color: #484848;
        }
        QPushButton[role="dialogSecondary"]:checked {
            background-color: #344B63;
            color: #FFFFFF;
            border: 1px solid #5294E2;
        }
        QPushButton[role="dialogSecondary"]:disabled {
            background-color: #2D2D2D;
            color: #6B6B6B;
            border-color: #3D3D3D;
        }
    )"));

    auto* rootLayout = new QHBoxLayout(this);
    rootLayout->setContentsMargins(14, 14, 14, 14);
    rootLayout->setSpacing(14);

    // 左侧：参考色卡图像交互视图
    auto* leftCol = new QVBoxLayout();
    leftCol->setContentsMargins(0, 0, 0, 0);
    leftCol->setSpacing(8);

    auto* headerRow = new QHBoxLayout();
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(8);
    auto* infoLabel = new QLabel(
        QStringLiteral("参考色卡图：%1  (%2 × %3 px)")
            .arg(m_imageTitle.isEmpty() ? QStringLiteral("未命名") : m_imageTitle)
            .arg(m_fullImageSize.width())
            .arg(m_fullImageSize.height()),
        this);
    infoLabel->setStyleSheet(QStringLiteral("color: #E2E2E2; font-size: 12px; font-weight: 600;"));
    m_zoomLabel = new QLabel(QStringLiteral("100%"), this);
    m_zoomLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 11px;"));
    auto* fitBtn = new QPushButton(QStringLiteral("适配窗口"), this);
    fitBtn->setObjectName(QStringLiteral("refColorCardFitButton"));
    fitBtn->setProperty("role", QStringLiteral("dialogSecondary"));
    fitBtn->setCursor(Qt::PointingHandCursor);
    headerRow->addWidget(infoLabel, 1);
    headerRow->addWidget(m_zoomLabel);
    headerRow->addWidget(fitBtn);
    leftCol->addLayout(headerRow);

    m_canvasWidget = new ReferenceColorCardCanvasWidget(this);
    leftCol->addWidget(m_canvasWidget, 1);
    rootLayout->addLayout(leftCol, 1);

    // 右侧：24 色卡检测、框选、旋转与确认控制栏
    auto* rightPanel = new QWidget(this);
    rightPanel->setFixedWidth(220);
    auto* rightCol = new QVBoxLayout(rightPanel);
    rightCol->setContentsMargins(0, 0, 0, 0);
    rightCol->setSpacing(9);

    m_okBtn = new QPushButton(QStringLiteral("确定"), rightPanel);
    m_okBtn->setObjectName(QStringLiteral("refColorCardOkButton"));
    m_okBtn->setProperty("role", QStringLiteral("dialogPrimary"));
    m_okBtn->setDefault(true);
    m_okBtn->setCursor(Qt::PointingHandCursor);

    m_cancelBtn = new QPushButton(QStringLiteral("取消"), rightPanel);
    m_cancelBtn->setObjectName(QStringLiteral("refColorCardCancelButton"));
    m_cancelBtn->setProperty("role", QStringLiteral("dialogSecondary"));
    m_cancelBtn->setCursor(Qt::PointingHandCursor);

    rightCol->addWidget(m_okBtn);
    rightCol->addWidget(m_cancelBtn);

    auto* divider = new QFrame(rightPanel);
    divider->setFrameShape(QFrame::HLine);
    divider->setStyleSheet(QStringLiteral("background-color: #3E3E3E; max-height: 1px; border: none;"));
    rightCol->addSpacing(2);
    rightCol->addWidget(divider);
    rightCol->addSpacing(2);

    auto* stdLbl = new QLabel(QStringLiteral("色卡标准"), rightPanel);
    stdLbl->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_standardCombo = new QComboBox(rightPanel);
    m_standardCombo->setObjectName(QStringLiteral("refColorCardStandardCombo"));
    m_standardCombo->addItems({
        algo::colorCardStandardName(algo::ColorCardStandard::CalibriteClassicNew),
        algo::colorCardStandardName(algo::ColorCardStandard::ColorCheckerClassicLegacy),
    });
    m_standardCombo->setCurrentIndex(static_cast<int>(m_options.standard));
    rightCol->addWidget(stdLbl);
    rightCol->addWidget(m_standardCombo);

    m_detectBtn = new QPushButton(QStringLiteral("一键自动检测并校色"), rightPanel);
    m_detectBtn->setObjectName(QStringLiteral("refColorCardDetectButton"));
    m_detectBtn->setProperty("role", QStringLiteral("dialogPrimary"));
    m_detectBtn->setCursor(Qt::PointingHandCursor);
    rightCol->addWidget(m_detectBtn);

    auto* assistRow = new QHBoxLayout();
    assistRow->setContentsMargins(0, 0, 0, 0);
    assistRow->setSpacing(6);
    m_roiBtn = new QPushButton(QStringLiteral("框选色卡"), rightPanel);
    m_roiBtn->setObjectName(QStringLiteral("refColorCardRoiButton"));
    m_roiBtn->setProperty("role", QStringLiteral("dialogSecondary"));
    m_roiBtn->setToolTip(QStringLiteral("在左侧参考图上拖拽框选 24 色卡区域进行精准检测"));
    m_roiBtn->setCheckable(true);
    m_roiBtn->setCursor(Qt::PointingHandCursor);

    m_rotateBtn = new QPushButton(QStringLiteral("旋转 90°"), rightPanel);
    m_rotateBtn->setObjectName(QStringLiteral("refColorCardRotateButton"));
    m_rotateBtn->setProperty("role", QStringLiteral("dialogSecondary"));
    m_rotateBtn->setToolTip(QStringLiteral("顺时针旋转色卡方向 90° 并重新评估 24 色块"));
    m_rotateBtn->setCursor(Qt::PointingHandCursor);

    assistRow->addWidget(m_roiBtn, 1);
    assistRow->addWidget(m_rotateBtn, 1);
    rightCol->addLayout(assistRow);

    m_overlayCheck = new QCheckBox(QStringLiteral("显示色卡定位网格"), rightPanel);
    m_overlayCheck->setObjectName(QStringLiteral("refColorCardOverlayCheck"));
    m_overlayCheck->setChecked(true);
    rightCol->addWidget(m_overlayCheck);

    m_statusLabel = new QLabel(rightPanel);
    m_statusLabel->setObjectName(QStringLiteral("refColorCardStatusLabel"));
    m_statusLabel->setWordWrap(true);
    setStatusMessage(
        QStringLiteral("请点击「一键自动检测并校色」或「框选色卡」在参考图中定位 24 色卡，确认后点击「确定」执行自动校色。"),
        false,
        false);
    rightCol->addWidget(m_statusLabel);

    auto* tipLbl = new QLabel(
        QStringLiteral("操作提示：\n• 拖拽 4 个角点可微调透视网格\n• 拖拽网格内部可整体移动位置\n• 滚轮缩放，右键/中键拖拽平移\n• 点击「确定」关闭窗口并执行自动校色"),
        rightPanel);
    tipLbl->setWordWrap(true);
    tipLbl->setStyleSheet(QStringLiteral("color: #909090; font-size: 11px; padding-top: 4px;"));
    rightCol->addWidget(tipLbl);
    rightCol->addStretch(1);

    rootLayout->addWidget(rightPanel);

    prepareOverviewBuffers();
    syncButtons();

    // 信号绑定
    connect(fitBtn, &QPushButton::clicked, m_canvasWidget, &ReferenceColorCardCanvasWidget::fitToView);
    connect(m_canvasWidget, &ReferenceColorCardCanvasWidget::zoomChanged, this, [this](int pct) {
        if (m_zoomLabel) {
            m_zoomLabel->setText(QStringLiteral("%1%").arg(pct));
        }
    });
    connect(m_canvasWidget, &ReferenceColorCardCanvasWidget::cornersChanged, this, [this](const std::array<QPointF, 4>& corners) {
        m_cornersImg = corners;
        evaluatePreviewFromCurrentCorners();
        syncButtons();
    });
    connect(m_canvasWidget, &ReferenceColorCardCanvasWidget::roiSelected, this, [this](const QRect& roi) {
        m_roiMode = false;
        m_syncingUi = true;
        m_roiBtn->setChecked(false);
        m_syncingUi = false;
        runDetectionAndPreview(roi);
    });
    connect(m_canvasWidget, &ReferenceColorCardCanvasWidget::roiCancelled, this, [this]() {
        m_roiMode = false;
        m_syncingUi = true;
        m_roiBtn->setChecked(false);
        m_syncingUi = false;
    });

    connect(m_standardCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_options.standard = (idx == 1)
            ? algo::ColorCardStandard::ColorCheckerClassicLegacy
            : algo::ColorCardStandard::CalibriteClassicNew;
        if (m_cornersImg.has_value()) {
            evaluatePreviewFromCurrentCorners();
        }
    });
    connect(m_detectBtn, &QPushButton::clicked, this, [this]() {
        if (m_roiMode) {
            m_roiMode = false;
            m_syncingUi = true;
            m_roiBtn->setChecked(false);
            m_syncingUi = false;
            m_canvasWidget->setRoiMode(false);
        }
        runDetectionAndPreview(std::nullopt);
    });
    connect(m_roiBtn, &QPushButton::toggled, this, [this](bool checked) {
        if (m_syncingUi) {
            return;
        }
        m_roiMode = checked;
        m_canvasWidget->setRoiMode(checked);
        if (checked) {
            setStatusMessage(QStringLiteral("请在左侧参考图上按住左键框选完整的 24 色卡区域（Esc 取消）。"), false, false);
        }
    });
    connect(m_rotateBtn, &QPushButton::clicked, this, &ReferenceColorCardDialog::onRotate90);
    connect(m_overlayCheck, &QCheckBox::toggled, this, [this](bool checked) {
        m_overlayVisible = checked;
        m_canvasWidget->setOverlayVisible(checked);
    });
    connect(m_okBtn, &QPushButton::clicked, this, &ReferenceColorCardDialog::onAcceptClicked);
    connect(m_cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
}

ReferenceColorCardDialog::~ReferenceColorCardDialog() = default;

void ReferenceColorCardDialog::prepareOverviewBuffers()
{
    if (!m_referenceDevice || !m_fullImageSize.isValid() || m_fullImageSize.isEmpty()) {
        return;
    }
    const int refW = m_fullImageSize.width();
    const int refH = m_fullImageSize.height();
    const int longest = std::max(refW, refH);
    const double scale = (longest > 2000) ? (2000.0 / static_cast<double>(longest)) : 1.0;
    const int ovW = std::max(1, static_cast<int>(std::lround(refW * scale)));
    const int ovH = std::max(1, static_cast<int>(std::lround(refH * scale)));
    m_overviewSize = QSize(ovW, ovH);
    m_overviewPixels.assign(static_cast<std::size_t>(ovW) * static_cast<std::size_t>(ovH) * 4U, 0);

    if (ovW == refW && ovH == refH) {
        m_referenceDevice->readRect(QRect(0, 0, refW, refH), m_overviewPixels.data(), ovW * 4);
    } else {
        m_referenceDevice->renderThumbnailRgba8(QRect(0, 0, refW, refH), ovW, ovH, m_overviewPixels.data(), ovW * 4);
    }

    QImage preview(ovW, ovH, QImage::Format_RGBA8888_Premultiplied);
    for (int y = 0; y < ovH; ++y) {
        std::memcpy(
            preview.scanLine(y),
            m_overviewPixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(ovW) * 4U,
            static_cast<std::size_t>(ovW) * 4U);
    }
    m_canvasWidget->setDisplayImage(preview, m_fullImageSize);
}

bool ReferenceColorCardDialog::readFullResRegion(
    const QRect& rect,
    std::vector<std::uint8_t>& outBuf,
    int& outStride) const
{
    if (!m_referenceDevice || rect.isEmpty()) {
        return false;
    }
    outStride = rect.width() * 4;
    outBuf.assign(static_cast<std::size_t>(rect.height()) * static_cast<std::size_t>(outStride), 0);
    m_referenceDevice->readRect(rect, outBuf.data(), outStride);
    return true;
}

void ReferenceColorCardDialog::runDetectionAndPreview(std::optional<QRect> roiImg)
{
    if (!m_referenceDevice || m_overviewPixels.empty()) {
        setStatusMessage(QStringLiteral("参考色卡图像无效。"), true);
        return;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const algo::Rgba8View ovView{
        m_overviewPixels.data(),
        m_overviewSize.width(),
        m_overviewSize.height(),
        m_overviewSize.width() * 4,
        true,
    };
    const auto reader = [this](const QRect& r, std::vector<std::uint8_t>& buf, int& stride) {
        return readFullResRegion(r, buf, stride);
    };
    const algo::AutoColorCalibrationResult res =
        algo::runAutoColorCalibration(m_fullImageSize, ovView, reader, m_options, roiImg);
    QApplication::restoreOverrideCursor();

    if (!res.success || !res.detection.found) {
        setStatusMessage(
            res.errorMessage.isEmpty()
                ? QStringLiteral("未检测到 24 色卡，请点击「框选色卡」在参考图中框出完整色卡。")
                : res.errorMessage,
            true);
        syncButtons();
        return;
    }

    m_cornersImg = res.detection.cornersImg;
    m_canvasWidget->setQuad(*m_cornersImg);
    std::array<double, 24> de{};
    std::array<bool, 24> sat{};
    for (std::size_t i = 0; i < 24; ++i) {
        de[i] = res.patches[i].deltaEAfter;
        sat[i] = res.patches[i].saturated;
    }
    m_canvasWidget->setPatchDiagnostics(de, sat);

    QString msg = QStringLiteral("已定位 24 色卡，点击「确定」即可执行校色。\n预估 ΔE2000：%1 → %2\n灰阶误差：%3 → %4")
                      .arg(res.meanDeltaEBefore, 0, 'f', 2)
                      .arg(res.meanDeltaEAfter, 0, 'f', 2)
                      .arg(res.grayBalanceErrorBefore, 0, 'f', 2)
                      .arg(res.grayBalanceErrorAfter, 0, 'f', 2);
    if (!res.warningMessage.isEmpty()) {
        msg += QStringLiteral("\n") + res.warningMessage;
    }
    setStatusMessage(msg, false, true);
    syncButtons();
}

void ReferenceColorCardDialog::evaluatePreviewFromCurrentCorners()
{
    if (!m_cornersImg.has_value() || !m_referenceDevice) {
        return;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto reader = [this](const QRect& r, std::vector<std::uint8_t>& buf, int& stride) {
        return readFullResRegion(r, buf, stride);
    };
    const algo::AutoColorCalibrationResult res =
        algo::calibrateFromColorCardCorners(m_fullImageSize, reader, *m_cornersImg, m_options);
    QApplication::restoreOverrideCursor();

    if (!res.success) {
        setStatusMessage(
            res.errorMessage.isEmpty() ? QStringLiteral("当前色卡网格拟合失败，请调整角点位置或旋转 90°。") : res.errorMessage,
            true);
        return;
    }

    std::array<double, 24> de{};
    std::array<bool, 24> sat{};
    for (std::size_t i = 0; i < 24; ++i) {
        de[i] = res.patches[i].deltaEAfter;
        sat[i] = res.patches[i].saturated;
    }
    m_canvasWidget->setPatchDiagnostics(de, sat);

    QString msg = QStringLiteral("已更新色卡定位，点击「确定」执行校色。\n预估 ΔE2000：%1 → %2\n灰阶误差：%3 → %4")
                      .arg(res.meanDeltaEBefore, 0, 'f', 2)
                      .arg(res.meanDeltaEAfter, 0, 'f', 2)
                      .arg(res.grayBalanceErrorBefore, 0, 'f', 2)
                      .arg(res.grayBalanceErrorAfter, 0, 'f', 2);
    if (!res.warningMessage.isEmpty()) {
        msg += QStringLiteral("\n") + res.warningMessage;
    }
    setStatusMessage(msg, false, true);
}

void ReferenceColorCardDialog::onRotate90()
{
    if (!m_cornersImg.has_value()) {
        return;
    }
    m_cornersImg = algo::rotateColorCardCorners90Cw(*m_cornersImg);
    m_canvasWidget->setQuad(*m_cornersImg);
    evaluatePreviewFromCurrentCorners();
}

void ReferenceColorCardDialog::onAcceptClicked()
{
    // 若用户尚未点击检测/框选就直接点确定，先尝试自动定位色卡
    if (!m_cornersImg.has_value()) {
        runDetectionAndPreview(std::nullopt);
        if (!m_cornersImg.has_value()) {
            return;
        }
    }
    accept();
}

algo::AutoColorCalibrationResult ReferenceColorCardDialog::executeCalibration() const
{
    const auto reader = [this](const QRect& r, std::vector<std::uint8_t>& buf, int& stride) {
        return readFullResRegion(r, buf, stride);
    };
    if (m_cornersImg.has_value()) {
        return algo::calibrateFromColorCardCorners(m_fullImageSize, reader, *m_cornersImg, m_options);
    }
    const algo::Rgba8View ovView{
        m_overviewPixels.empty() ? nullptr : m_overviewPixels.data(),
        m_overviewSize.width(),
        m_overviewSize.height(),
        m_overviewSize.width() * 4,
        true,
    };
    return algo::runAutoColorCalibration(m_fullImageSize, ovView, reader, m_options);
}

void ReferenceColorCardDialog::setStatusMessage(const QString& text, bool isError, bool isSuccess)
{
    if (!m_statusLabel) {
        return;
    }
    m_statusLabel->setText(text);
    if (isError) {
        m_statusLabel->setStyleSheet(QStringLiteral(
            "background-color: #2B2220; border: 1px solid #6E433A; border-radius: 4px; padding: 6px 8px; color: #F2A679; font-size: 11px;"));
    } else if (isSuccess) {
        m_statusLabel->setStyleSheet(QStringLiteral(
            "background-color: #212A24; border: 1px solid #3C5E48; border-radius: 4px; padding: 6px 8px; color: #9ED9A8; font-size: 11px;"));
    } else {
        m_statusLabel->setStyleSheet(QStringLiteral(
            "background-color: #242424; border: 1px solid #3D3D3D; border-radius: 4px; padding: 6px 8px; color: #B4B4B4; font-size: 11px;"));
    }
}

void ReferenceColorCardDialog::syncButtons()
{
    const bool hasQuad = m_cornersImg.has_value();
    if (m_rotateBtn) {
        m_rotateBtn->setEnabled(hasQuad);
    }
    if (m_overlayCheck) {
        m_overlayCheck->setEnabled(hasQuad);
    }
}

} // namespace yh::editor

#include "ReferenceColorCardDialog.moc"
