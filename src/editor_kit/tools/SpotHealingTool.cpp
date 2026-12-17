#include "editor_kit/tools/SpotHealingTool.h"

#include "document/Document.h"
#include "editor_kit/canvas/ViewportTransform.h"

#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace yh::editor {

namespace {

int stepHealingBrushDiameter(int current, bool increase) noexcept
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

struct ScopedWaitCursor {
    ScopedWaitCursor() { QGuiApplication::setOverrideCursor(Qt::WaitCursor); }
    ~ScopedWaitCursor() { QGuiApplication::restoreOverrideCursor(); }
};

} // namespace

SpotHealingTool::SpotHealingTool(QObject* parent)
    : QObject(parent)
{
}

SpotHealingTool::~SpotHealingTool()
{
    cancelStroke();
}

QCursor SpotHealingTool::hoverCursor(const ToolContext& /*ctx*/, const QPointF& /*canvasPos*/) const
{
    return Qt::CrossCursor;
}

void SpotHealingTool::onActivate(const ToolContext& /*ctx*/)
{
    m_statusHint.clear();
    emit overlayUpdated();
}

void SpotHealingTool::onDeactivate(const ToolContext& /*ctx*/)
{
    cancelStroke();
    m_hasHover = false;
    m_statusHint.clear();
    emit overlayUpdated();
}

void SpotHealingTool::setDiameter(int px)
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

void SpotHealingTool::setHardness(int percent)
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

void SpotHealingTool::setOpacity(int percent)
{
    const int clamped = std::clamp(percent, 1, 100);
    if (m_opacity == clamped) {
        return;
    }
    m_opacity = clamped;
    emit parametersChanged();
}

void SpotHealingTool::setSpacing(int percent)
{
    const int clamped = std::clamp(percent, 1, 100);
    if (m_spacing == clamped) {
        return;
    }
    m_spacing = clamped;
    emit parametersChanged();
}

void SpotHealingTool::setHealingMode(algo::SpotHealingMode mode)
{
    if (m_healingMode == mode) {
        return;
    }
    m_healingMode = mode;
    emit parametersChanged();
}

void SpotHealingTool::setBlendMode(algo::BlendMode mode)
{
    if (m_blendMode == mode) {
        return;
    }
    m_blendMode = mode;
    emit parametersChanged();
}

void SpotHealingTool::setSampleAllLayers(bool enabled)
{
    if (m_sampleAllLayers == enabled) {
        return;
    }
    m_sampleAllLayers = enabled;
    m_statusHint.clear();
    emit parametersChanged();
    emit overlayUpdated();
}

void SpotHealingTool::resetStrokeState()
{
    cancelStroke();
    m_hasLastStrokeEnd = false;
    m_statusHint.clear();
    emit overlayUpdated();
}

void SpotHealingTool::ensureBrushMaskCache()
{
    if (m_brushMaskDirty || m_brushMaskCache.size != m_diameter) {
        m_brushMaskCache = algo::buildRadialBrushMask(m_diameter, static_cast<float>(m_hardness) / 100.0f);
        m_brushMaskDirty = false;
    }
}

void SpotHealingTool::cancelStroke()
{
    m_painting = false;
    m_strokeMask.reset();
    m_strokeBounds = QRect();
    m_distanceRemainder = 0.0;
}

void SpotHealingTool::stampDabToMask(const ToolContext& ctx, const QPointF& centerCanvas)
{
    if (!ctx.document || !m_strokeMask) {
        return;
    }
    ensureBrushMaskCache();
    const int size = m_brushMaskCache.size;
    if (size <= 0 || m_brushMaskCache.alpha.empty()) {
        return;
    }

    const QRect canvasRect(QPoint(0, 0), ctx.document->canvasSize());
    const int rawLeft = static_cast<int>(std::floor(centerCanvas.x() - static_cast<double>(size) * 0.5 + 0.5));
    const int rawTop = static_cast<int>(std::floor(centerCanvas.y() - static_cast<double>(size) * 0.5 + 0.5));
    const QRect dabRect = QRect(rawLeft, rawTop, size, size).intersected(canvasRect);
    if (dabRect.isEmpty()) {
        return;
    }

    const int w = dabRect.width();
    const int h = dabRect.height();
    const int offX = dabRect.left() - rawLeft;
    const int offY = dabRect.top() - rawTop;

    std::vector<std::uint8_t> existing(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
    m_strokeMask->readRect(dabRect, existing.data(), w);

    // 取逐像素最大值叠加笔触蒙版：连续来回涂抹保持平滑羽化边缘而不产生硬环叠加伪影
    for (int y = 0; y < h; ++y) {
        std::uint8_t* dstRow = existing.data() + static_cast<std::size_t>(y) * w;
        const std::uint8_t* srcRow = m_brushMaskCache.alpha.data()
            + static_cast<std::size_t>(y + offY) * static_cast<std::size_t>(size) + offX;
        for (int x = 0; x < w; ++x) {
            if (srcRow[x] > dstRow[x]) {
                dstRow[x] = srcRow[x];
            }
        }
    }

    m_strokeMask->writeRect(dabRect, existing.data(), w);
    m_strokeBounds = m_strokeBounds.isEmpty() ? dabRect : m_strokeBounds.united(dabRect);
}

void SpotHealingTool::stampLineToMask(
    const ToolContext& ctx,
    const QPointF& fromCanvas,
    const QPointF& toCanvas)
{
    const double dx = toCanvas.x() - fromCanvas.x();
    const double dy = toCanvas.y() - fromCanvas.y();
    const double segLen = std::hypot(dx, dy);
    if (segLen < 1e-4) {
        return;
    }

    const double stepPx = std::max(1.0, static_cast<double>(m_diameter) * static_cast<double>(m_spacing) / 100.0);
    double d = stepPx - m_distanceRemainder;
    while (d <= segLen) {
        const double t = d / segLen;
        const QPointF pos(fromCanvas.x() + dx * t, fromCanvas.y() + dy * t);
        stampDabToMask(ctx, pos);
        d += stepPx;
    }
    m_distanceRemainder = segLen - (d - stepPx);
}

void SpotHealingTool::onPointerPress(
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
            cancelStroke();
            emit overlayUpdated();
        }
        return;
    }
    if (btn != Qt::LeftButton) {
        return;
    }

    if (!ctx.document->canPaintOnActiveLayer()) {
        m_statusHint = QStringLiteral("当前目标图层已锁定或非栅格图层，无法执行污点修复");
        emit overlayUpdated();
        return;
    }

    auto activeLayer = ctx.document->activeLayer();
    if (!m_sampleAllLayers && activeLayer && !activeLayer->hasVisualContent()) {
        m_statusHint = QStringLiteral("当前图层为空白：请勾选「对所有图层取样」进行非破坏性修复");
        emit overlayUpdated();
        return;
    }

    m_statusHint.clear();
    m_strokeMask = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
    m_strokeBounds = QRect();
    m_painting = true;
    m_distanceRemainder = 0.0;

    if ((mods & Qt::ShiftModifier) != 0 && m_hasLastStrokeEnd) {
        stampLineToMask(ctx, m_lastStrokeEnd, canvasPos);
    } else {
        stampDabToMask(ctx, canvasPos);
    }

    m_lastDabPos = canvasPos;
    emit overlayUpdated();
}

void SpotHealingTool::onPointerMove(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButtons btns,
    Qt::KeyboardModifiers /*mods*/)
{
    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (m_painting && (btns & Qt::LeftButton)) {
        stampLineToMask(ctx, m_lastDabPos, canvasPos);
        m_lastDabPos = canvasPos;
    }

    emit overlayUpdated();
}

void SpotHealingTool::onPointerRelease(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    if (btn != Qt::LeftButton || !m_painting) {
        return;
    }

    auto mask = std::move(m_strokeMask);
    const QRect bounds = m_strokeBounds;
    m_painting = false;
    m_strokeBounds = QRect();
    m_distanceRemainder = 0.0;
    m_lastStrokeEnd = canvasPos;
    m_hasLastStrokeEnd = true;

    if (ctx.document && mask && !bounds.isEmpty()) {
        ScopedWaitCursor waitGuard;
        ctx.document->applySpotHealingMask(
            *mask,
            bounds,
            m_healingMode,
            m_sampleAllLayers,
            static_cast<float>(m_opacity) / 100.0f,
            m_blendMode);
    }

    emit overlayUpdated();
}

bool SpotHealingTool::onKeyPress(const ToolContext& /*ctx*/, QKeyEvent* event)
{
    if (!event) {
        return false;
    }

    if (event->key() == Qt::Key_Escape && m_painting) {
        cancelStroke();
        emit overlayUpdated();
        return true;
    }

    const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
    if (event->key() == Qt::Key_BracketLeft || event->key() == Qt::Key_BraceLeft) {
        if (shift || event->key() == Qt::Key_BraceLeft) {
            setHardness(m_hardness - 25);
        } else {
            setDiameter(stepHealingBrushDiameter(m_diameter, false));
        }
        return true;
    }
    if (event->key() == Qt::Key_BracketRight || event->key() == Qt::Key_BraceRight) {
        if (shift || event->key() == Qt::Key_BraceRight) {
            setHardness(m_hardness + 25);
        } else {
            setDiameter(stepHealingBrushDiameter(m_diameter, true));
        }
        return true;
    }
    return false;
}

void SpotHealingTool::paintOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (!ctx.document || !ctx.viewportTransform) {
        return;
    }

    const ViewportTransform* vt = ctx.viewportTransform;
    const double zoom = vt->zoom();

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    // 1. 拖拽涂抹中：在覆盖层实时绘制 Photoshop 经典半透明炭黑色笔触蒙版（不触发任何底图重合成）
    if (m_painting && m_strokeMask && !m_strokeBounds.isEmpty()) {
        const QRect vpRect = painter.viewport();
        const QPointF cTopLeft = vt->screenToCanvas(QPointF(vpRect.left(), vpRect.top()));
        const QPointF cBotRight = vt->screenToCanvas(QPointF(vpRect.right() + 1, vpRect.bottom() + 1));
        const QRect visibleCanvas(
            static_cast<int>(std::floor(cTopLeft.x())) - 1,
            static_cast<int>(std::floor(cTopLeft.y())) - 1,
            static_cast<int>(std::ceil(cBotRight.x() - cTopLeft.x())) + 3,
            static_cast<int>(std::ceil(cBotRight.y() - cTopLeft.y())) + 3);

        const QRect drawRect = m_strokeBounds
            .intersected(visibleCanvas)
            .intersected(QRect(QPoint(0, 0), ctx.document->canvasSize()));

        if (!drawRect.isEmpty()) {
            const int rw = drawRect.width();
            const int rh = drawRect.height();
            const int maxSide = std::max(rw, rh);
            const int step = (maxSide > 1024) ? ((maxSide + 1023) / 1024) : 1;
            const int outW = std::max(1, (rw + step - 1) / step);
            const int outH = std::max(1, (rh + step - 1) / step);

            QImage previewImg(outW, outH, QImage::Format_ARGB32_Premultiplied);
            previewImg.fill(0);

            if (step == 1) {
                std::vector<std::uint8_t> alphaBuf(static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh), 0);
                m_strokeMask->readRect(drawRect, alphaBuf.data(), rw);

                for (int y = 0; y < rh; ++y) {
                    auto* dstLine = reinterpret_cast<std::uint32_t*>(previewImg.scanLine(y));
                    const std::uint8_t* srcLine = alphaBuf.data() + static_cast<std::size_t>(y) * rw;
                    for (int x = 0; x < rw; ++x) {
                        const std::uint32_t m = srcLine[x];
                        if (m == 0U) {
                            continue;
                        }
                        const std::uint32_t a = (m * 165U + 127U) / 255U;
                        const std::uint32_t c = (a * 22U + 127U) / 255U;
                        dstLine[x] = (a << 24U) | (c << 16U) | (c << 8U) | c;
                    }
                }
            } else {
                // 超大画布缩小视口快速采样预览，确保内存与帧率恒定受控
                for (int oy = 0; oy < outH; ++oy) {
                    const int cy = std::min(drawRect.top() + oy * step, drawRect.bottom());
                    auto* dstLine = reinterpret_cast<std::uint32_t*>(previewImg.scanLine(oy));
                    for (int ox = 0; ox < outW; ++ox) {
                        const int cx = std::min(drawRect.left() + ox * step, drawRect.right());
                        const core::TileCoord tc = core::PaintDevice::pixelToTile(cx, cy);
                        auto tile = m_strokeMask->tileForRead(tc);
                        if (!tile) {
                            continue;
                        }
                        const int lx = cx - tc.x * core::kTileSize;
                        const int ly = cy - tc.y * core::kTileSize;
                        const std::uint32_t m = tile->data()[static_cast<std::size_t>(ly) * core::kTileSize + lx];
                        if (m == 0U) {
                            continue;
                        }
                        const std::uint32_t a = (m * 165U + 127U) / 255U;
                        const std::uint32_t c = (a * 22U + 127U) / 255U;
                        dstLine[ox] = (a << 24U) | (c << 16U) | (c << 8U) | c;
                    }
                }
            }

            const QPointF sTL = vt->canvasToScreen(QPointF(drawRect.left(), drawRect.top()));
            const QPointF sBR = vt->canvasToScreen(QPointF(drawRect.right() + 1, drawRect.bottom() + 1));
            painter.setRenderHint(QPainter::SmoothPixmapTransform, zoom < 2.0);
            painter.drawImage(QRectF(sTL, sBR), previewImg);
        }
    }

    // 2. 绘制清晰双环画笔光标
    if (m_hasHover) {
        const QPointF sPos = vt->canvasToScreen(m_hoverCanvasPos);
        const double sRadius = std::max(2.5, static_cast<double>(m_diameter) * 0.5 * zoom);

        painter.setPen(QPen(QColor(0, 0, 0, 195), 2.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(sPos, sRadius, sRadius);

        painter.setPen(QPen(QColor(250, 250, 250, 235), 1.1));
        painter.drawEllipse(sPos, sRadius, sRadius);
    }

    // 3. 顶部友好状态提示胶囊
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
