#include "editor_kit/widgets/HsvColorWheelWidget.h"

#include "editor_kit/ColorService.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace yh::editor {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kRedAngleDeg = 210.0; // 红(H=0°)在8点钟方向，顺时针为黄->绿(12点)->青->蓝->品红

double hueToAngleRad(double hueDeg) noexcept
{
    return (kRedAngleDeg - hueDeg) * kDegToRad;
}

double angleRadToHueDeg(double angleRad) noexcept
{
    const double deg = angleRad * kRadToDeg;
    double hue = std::fmod(kRedAngleDeg - deg, 360.0);
    if (hue < 0.0) {
        hue += 360.0;
    }
    return hue;
}

} // namespace

class HsvColorWheelWidget::WheelCanvas final : public QWidget {
public:
    explicit WheelCanvas(ColorService* service, QWidget* parent = nullptr)
        : QWidget(parent)
        , m_colorService(service)
    {
        setFixedSize(134, 134);
        setMouseTracking(true);
        setCursor(Qt::CrossCursor);
    }

    void refresh()
    {
        m_triangleDirty = true;
        update();
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override
    {
        const qreal dpr = devicePixelRatioF();
        const int physW = std::max(1, static_cast<int>(std::lround(width() * dpr)));
        const int physH = std::max(1, static_cast<int>(std::lround(height() * dpr)));

        if (m_ringCache.size() != QSize(physW, physH)) {
            rebuildRingCache(physW, physH);
            m_triangleDirty = true;
        }

        const core::HsvColor hsv = m_colorService ? m_colorService->hsv() : core::HsvColor{7.0f, 0.84f, 0.69f};
        if (m_triangleDirty || std::fabs(m_cachedHue - hsv.h) > 0.05f || m_triangleCache.size() != QSize(physW, physH)) {
            rebuildTriangleCache(physW, physH, hsv.h);
            m_cachedHue = hsv.h;
            m_triangleDirty = false;
        }

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

        painter.drawImage(rect(), m_ringCache);
        painter.drawImage(rect(), m_triangleCache);

        const QPointF center(width() * 0.5, height() * 0.5);
        const double outerR = std::min(width(), height()) * 0.5 - 3.0;
        const double innerR = outerR * 0.74;
        const double midRingR = (outerR + innerR) * 0.5;

        // 绘制色相环圆圈指示器
        const double hueRad = hueToAngleRad(hsv.h);
        const QPointF huePt(center.x() + midRingR * std::cos(hueRad),
                            center.y() - midRingR * std::sin(hueRad));
        drawHandle(painter, huePt, 6.0);

        // 绘制 SV 三角形内部圆圈指示器
        QPointF pHue;
        QPointF pWhite;
        QPointF pBlack;
        triangleVertices(center, innerR - 1.5, hsv.h, pHue, pWhite, pBlack);

        const double wHue = static_cast<double>(hsv.s) * static_cast<double>(hsv.v);
        const double wWhite = (1.0 - static_cast<double>(hsv.s)) * static_cast<double>(hsv.v);
        const double wBlack = 1.0 - static_cast<double>(hsv.v);
        const QPointF svPt = pHue * wHue + pWhite * wWhite + pBlack * wBlack;
        drawHandle(painter, svPt, 6.0);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton || !m_colorService) {
            return;
        }
        const QPointF center(width() * 0.5, height() * 0.5);
        const double outerR = std::min(width(), height()) * 0.5 - 3.0;
        const double innerR = outerR * 0.74;
        const double dist = std::hypot(event->position().x() - center.x(), event->position().y() - center.y());

        if (dist >= innerR - 2.0 && dist <= outerR + 4.0) {
            m_dragMode = DragMode::HueRing;
            updateHueFromPoint(event->position());
        } else if (dist < innerR) {
            m_dragMode = DragMode::SvTriangle;
            updateSvFromPoint(event->position());
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!m_colorService || !(event->buttons() & Qt::LeftButton)) {
            return;
        }
        if (m_dragMode == DragMode::HueRing) {
            updateHueFromPoint(event->position());
        } else if (m_dragMode == DragMode::SvTriangle) {
            updateSvFromPoint(event->position());
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            m_dragMode = DragMode::None;
        }
    }

private:
    enum class DragMode { None, HueRing, SvTriangle };

    static void triangleVertices(
        const QPointF& center, double radius, double hueDeg,
        QPointF& pHue, QPointF& pWhite, QPointF& pBlack)
    {
        const double aHue = hueToAngleRad(hueDeg);
        const double aWhite = aHue - (120.0 * kDegToRad);
        const double aBlack = aHue + (120.0 * kDegToRad);

        pHue = QPointF(center.x() + radius * std::cos(aHue), center.y() - radius * std::sin(aHue));
        pWhite = QPointF(center.x() + radius * std::cos(aWhite), center.y() - radius * std::sin(aWhite));
        pBlack = QPointF(center.x() + radius * std::cos(aBlack), center.y() - radius * std::sin(aBlack));
    }

    static void drawHandle(QPainter& painter, const QPointF& pt, double radius)
    {
        painter.setPen(QPen(QColor(0, 0, 0, 170), 3.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(pt, radius, radius);

        painter.setPen(QPen(QColor(0xF5, 0xF5, 0xF5), 1.8));
        painter.drawEllipse(pt, radius, radius);
    }

    void rebuildRingCache(int physW, int physH)
    {
        m_ringCache = QImage(physW, physH, QImage::Format_ARGB32_Premultiplied);
        m_ringCache.fill(Qt::transparent);

        const double cx = physW * 0.5;
        const double cy = physH * 0.5;
        const double outerR = std::min(physW, physH) * 0.5 - 3.0 * devicePixelRatioF();
        const double innerR = outerR * 0.74;

        for (int y = 0; y < physH; ++y) {
            auto* row = reinterpret_cast<QRgb*>(m_ringCache.scanLine(y));
            const double dy = cy - (static_cast<double>(y) + 0.5);
            for (int x = 0; x < physW; ++x) {
                const double dx = (static_cast<double>(x) + 0.5) - cx;
                const double r = std::hypot(dx, dy);

                if (r < innerR - 1.2 || r > outerR + 1.2) {
                    continue;
                }

                double alpha = 1.0;
                if (r < innerR + 0.5) {
                    alpha = std::clamp(r - (innerR - 0.5), 0.0, 1.0);
                } else if (r > outerR - 0.5) {
                    alpha = std::clamp((outerR + 0.5) - r, 0.0, 1.0);
                }

                if (alpha <= 0.0) {
                    continue;
                }

                const double hue = angleRadToHueDeg(std::atan2(dy, dx));
                const core::Rgba8 rgb = core::hsvToRgba8({static_cast<float>(hue), 1.0f, 1.0f});
                const int a = static_cast<int>(std::lround(alpha * 255.0));
                row[x] = qRgba(
                    (rgb.r * a) / 255,
                    (rgb.g * a) / 255,
                    (rgb.b * a) / 255,
                    a);
            }
        }
    }

    void rebuildTriangleCache(int physW, int physH, double hueDeg)
    {
        m_triangleCache = QImage(physW, physH, QImage::Format_ARGB32_Premultiplied);
        m_triangleCache.fill(Qt::transparent);

        const double cx = physW * 0.5;
        const double cy = physH * 0.5;
        const double outerR = std::min(physW, physH) * 0.5 - 3.0 * devicePixelRatioF();
        const double innerR = outerR * 0.74 - 1.5 * devicePixelRatioF();

        QPointF pH;
        QPointF pW;
        QPointF pB;
        triangleVertices(QPointF(cx, cy), innerR, hueDeg, pH, pW, pB);

        const double denom = (pW.y() - pB.y()) * (pH.x() - pB.x())
            + (pB.x() - pW.x()) * (pH.y() - pB.y());
        if (std::fabs(denom) < 1e-6) {
            return;
        }

        const core::Rgba8 pureHue = core::hsvToRgba8({static_cast<float>(hueDeg), 1.0f, 1.0f});

        const int minX = std::max(0, static_cast<int>(std::floor(std::min({pH.x(), pW.x(), pB.x()}))) - 1);
        const int maxX = std::min(physW - 1, static_cast<int>(std::ceil(std::max({pH.x(), pW.x(), pB.x()}))) + 1);
        const int minY = std::max(0, static_cast<int>(std::floor(std::min({pH.y(), pW.y(), pB.y()}))) - 1);
        const int maxY = std::min(physH - 1, static_cast<int>(std::ceil(std::max({pH.y(), pW.y(), pB.y()}))) + 1);

        const double invEdgeScale = 1.0 / std::max(1.0, innerR * 1.5);

        for (int y = minY; y <= maxY; ++y) {
            auto* row = reinterpret_cast<QRgb*>(m_triangleCache.scanLine(y));
            const double py = static_cast<double>(y) + 0.5;
            for (int x = minX; x <= maxX; ++x) {
                const double px = static_cast<double>(x) + 0.5;
                const double wH = ((pW.y() - pB.y()) * (px - pB.x()) + (pB.x() - pW.x()) * (py - pB.y())) / denom;
                const double wW = ((pB.y() - pH.y()) * (px - pB.x()) + (pH.x() - pB.x()) * (py - pB.y())) / denom;
                const double wB = 1.0 - wH - wW;

                const double minW = std::min({wH, wW, wB});
                if (minW < -invEdgeScale) {
                    continue;
                }

                const double alpha = std::clamp((minW / invEdgeScale) + 1.0, 0.0, 1.0);
                const double ch = std::clamp(wH, 0.0, 1.0);
                const double cw = std::clamp(wW, 0.0, 1.0);
                const double cb = std::clamp(wB, 0.0, 1.0);
                const double sum = std::max(1e-6, ch + cw + cb);

                const double nh = ch / sum;
                const double nw = cw / sum;
                const double rf = nh * pureHue.r + nw * 255.0;
                const double gf = nh * pureHue.g + nw * 255.0;
                const double bf = nh * pureHue.b + nw * 255.0;

                const int a = static_cast<int>(std::lround(alpha * 255.0));
                const int r = static_cast<int>(std::clamp(std::lround(rf), 0L, 255L));
                const int g = static_cast<int>(std::clamp(std::lround(gf), 0L, 255L));
                const int b = static_cast<int>(std::clamp(std::lround(bf), 0L, 255L));
                row[x] = qRgba((r * a) / 255, (g * a) / 255, (b * a) / 255, a);
            }
        }
    }

    void updateHueFromPoint(const QPointF& pos)
    {
        const QPointF center(width() * 0.5, height() * 0.5);
        const double dx = pos.x() - center.x();
        const double dy = center.y() - pos.y();
        const double hue = angleRadToHueDeg(std::atan2(dy, dx));

        core::HsvColor hsv = m_colorService->hsv();
        hsv.h = static_cast<float>(hue);
        m_colorService->setHsv(hsv);
    }

    void updateSvFromPoint(const QPointF& pos)
    {
        const QPointF center(width() * 0.5, height() * 0.5);
        const double outerR = std::min(width(), height()) * 0.5 - 3.0;
        const double innerR = outerR * 0.74 - 1.5;

        core::HsvColor hsv = m_colorService->hsv();
        QPointF pH;
        QPointF pW;
        QPointF pB;
        triangleVertices(center, innerR, hsv.h, pH, pW, pB);

        const double denom = (pW.y() - pB.y()) * (pH.x() - pB.x())
            + (pB.x() - pW.x()) * (pH.y() - pB.y());
        if (std::fabs(denom) < 1e-6) {
            return;
        }

        double wH = ((pW.y() - pB.y()) * (pos.x() - pB.x()) + (pB.x() - pW.x()) * (pos.y() - pB.y())) / denom;
        double wW = ((pB.y() - pH.y()) * (pos.x() - pB.x()) + (pH.x() - pB.x()) * (pos.y() - pB.y())) / denom;
        double wB = 1.0 - wH - wW;

        wH = std::max(0.0, wH);
        wW = std::max(0.0, wW);
        wB = std::max(0.0, wB);
        const double sum = wH + wW + wB;
        if (sum > 1e-6) {
            wH /= sum;
            wW /= sum;
        }

        const double v = std::clamp(wH + wW, 0.0, 1.0);
        const double s = (v > 1e-6) ? std::clamp(wH / v, 0.0, 1.0) : 0.0;

        hsv.s = static_cast<float>(s);
        hsv.v = static_cast<float>(v);
        m_colorService->setHsv(hsv);
    }

    ColorService* m_colorService = nullptr;
    QImage m_ringCache;
    QImage m_triangleCache;
    double m_cachedHue = -1.0;
    bool m_triangleDirty = true;
    DragMode m_dragMode = DragMode::None;
};

HsvColorWheelWidget::HsvColorWheelWidget(ColorService* colorService, QWidget* parent)
    : QWidget(parent)
    , m_colorService(colorService)
{
    setObjectName(QStringLiteral("hsvColorWheelWidget"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 3, 0, 3);
    layout->setSpacing(5);
    layout->setAlignment(Qt::AlignHCenter);

    m_wheelCanvas = new WheelCanvas(m_colorService, this);
    layout->addWidget(m_wheelCanvas, 0, Qt::AlignHCenter);

    auto* hexRow = new QHBoxLayout();
    hexRow->setContentsMargins(0, 0, 0, 0);
    hexRow->setSpacing(8);
    hexRow->setAlignment(Qt::AlignCenter);

    m_swatchLabel = new QLabel(this);
    m_swatchLabel->setObjectName(QStringLiteral("colorSwatchLabel"));
    m_swatchLabel->setFixedSize(18, 18);

    m_hexEdit = new QLineEdit(this);
    m_hexEdit->setObjectName(QStringLiteral("colorHexEdit"));
    m_hexEdit->setFixedWidth(74);
    m_hexEdit->setMaxLength(7);
    m_hexEdit->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_hexEdit->setStyleSheet(QStringLiteral(R"(
        QLineEdit#colorHexEdit {
            background-color: transparent;
            color: #D2D2D2;
            border: 1px solid transparent;
            border-radius: 3px;
            padding: 1px 3px;
            font-family: "Consolas", "Cascadia Mono", monospace;
            font-size: 12px;
        }
        QLineEdit#colorHexEdit:hover {
            border-color: #4A4A4A;
            background-color: #282828;
        }
        QLineEdit#colorHexEdit:focus {
            border-color: #5294E2;
            background-color: #242424;
        }
    )"));

    hexRow->addWidget(m_swatchLabel);
    hexRow->addWidget(m_hexEdit);
    layout->addLayout(hexRow);

    if (m_colorService) {
        connect(m_colorService, &ColorService::colorChanged, this, [this](const core::Rgba8&, const core::HsvColor&) {
            syncFromService();
        });
    }

    connect(m_hexEdit, &QLineEdit::editingFinished, this, [this]() {
        if (m_updatingUi || !m_colorService) {
            return;
        }
        if (!m_colorService->setHexString(m_hexEdit->text())) {
            syncFromService();
        }
    });

    syncFromService();
}

QString HsvColorWheelWidget::hexText() const
{
    return m_hexEdit ? m_hexEdit->text() : QString();
}

void HsvColorWheelWidget::syncFromService()
{
    if (!m_colorService) {
        return;
    }
    m_updatingUi = true;
    const QString hex = m_colorService->hexString();
    m_swatchLabel->setStyleSheet(QStringLiteral(
        "QLabel#colorSwatchLabel { background-color: %1; border: 1px solid #727272; border-radius: 2px; }")
                                     .arg(hex));
    m_hexEdit->setText(hex);
    m_wheelCanvas->refresh();
    m_updatingUi = false;
}

} // namespace yh::editor
