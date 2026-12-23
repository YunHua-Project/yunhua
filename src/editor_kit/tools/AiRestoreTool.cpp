#include "editor_kit/tools/AiRestoreTool.h"

#include "algo/HealingOps.h"
#include "document/Document.h"
#include "editor_kit/canvas/ViewportTransform.h"

#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <vector>

namespace yh::editor {

namespace {

int stepAiBrushDiameter(int current, bool increase) noexcept
{
    if (increase) {
        if (current < 10) return current + 1;
        if (current < 50) return std::min(500, current + 5);
        if (current < 100) return std::min(500, current + 10);
        return std::min(500, current + 25);
    }
    if (current <= 10) return std::max(5, current - 1);
    if (current <= 50) return std::max(5, current - 5);
    if (current <= 100) return std::max(5, current - 10);
    return std::max(5, current - 25);
}

QRect makeClampedBoxRect(const QPointF& p0, const QPointF& p1, const QSize& canvasSize, bool square)
{
    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        return {};
    }
    double x0 = p0.x();
    double y0 = p0.y();
    double x1 = p1.x();
    double y1 = p1.y();
    if (square) {
        const double dx = x1 - x0;
        const double dy = y1 - y0;
        const double side = std::max(std::abs(dx), std::abs(dy));
        x1 = x0 + (dx >= 0.0 ? side : -side);
        y1 = y0 + (dy >= 0.0 ? side : -side);
    }

    const int left = std::clamp(static_cast<int>(std::floor(std::min(x0, x1))), 0, canvasSize.width() - 1);
    const int top = std::clamp(static_cast<int>(std::floor(std::min(y0, y1))), 0, canvasSize.height() - 1);
    const int right = std::clamp(static_cast<int>(std::ceil(std::max(x0, x1))) - 1, left, canvasSize.width() - 1);
    const int bottom = std::clamp(static_cast<int>(std::ceil(std::max(y0, y1))) - 1, top, canvasSize.height() - 1);
    return QRect(QPoint(left, top), QPoint(right, bottom));
}

} // namespace

AiRestoreTool::AiRestoreTool(QObject* parent)
    : QObject(parent)
{
}

QCursor AiRestoreTool::hoverCursor(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (m_busy) {
        return Qt::WaitCursor;
    }
    if (m_selectionMode == AiRestoreSelectionMode::Box && !m_boxRect.isEmpty()) {
        switch (hitTestBoxHandle(ctx, canvasPos)) {
        case BoxDragKind::ResizeTopLeft:
        case BoxDragKind::ResizeBottomRight:
            return Qt::SizeFDiagCursor;
        case BoxDragKind::ResizeTopRight:
        case BoxDragKind::ResizeBottomLeft:
            return Qt::SizeBDiagCursor;
        case BoxDragKind::ResizeTop:
        case BoxDragKind::ResizeBottom:
            return Qt::SizeVerCursor;
        case BoxDragKind::ResizeLeft:
        case BoxDragKind::ResizeRight:
            return Qt::SizeHorCursor;
        case BoxDragKind::Move:
            return Qt::SizeAllCursor;
        default:
            break;
        }
    }
    return Qt::CrossCursor;
}

void AiRestoreTool::onActivate(const ToolContext& /*ctx*/)
{
    m_statusHint.clear();
    emit overlayUpdated();
}

void AiRestoreTool::onDeactivate(const ToolContext& ctx)
{
    if (m_eraseResultSession.has_value() && ctx.document) {
        ctx.document->cancelPaintStroke(*m_eraseResultSession);
        m_eraseResultSession.reset();
    }
    if (m_comparingOriginal) {
        setComparingOriginal(false);
    }
    m_dragging = false;
    m_boxDragKind = BoxDragKind::None;
    m_hasHover = false;
    m_statusHint.clear();
    emit overlayUpdated();
}

void AiRestoreTool::setSelectionMode(AiRestoreSelectionMode mode)
{
    if (m_selectionMode == mode) {
        return;
    }

    const AiRestoreSelectionMode prevMode = m_selectionMode;
    const bool hadMaskBefore = hasMask();

    if (mode == AiRestoreSelectionMode::Brush) {
        // 框选 -> 涂抹：若已有框选范围，自动转为可精细擦绘的涂抹蒙版，方便用户擦除不想修改的角落
        if (prevMode == AiRestoreSelectionMode::Box && !m_boxRect.isEmpty()) {
            m_maskDevice = buildMaskDeviceFromRect(m_boxRect);
            m_maskBounds = m_boxRect;
            m_cachedClusters = {m_boxRect};
            m_boxRect = QRect();
        }
    } else if (mode == AiRestoreSelectionMode::Box) {
        // 涂抹 -> 框选：若已有涂抹范围，转为其外接矩形框以便继续拖拽调整
        if (prevMode == AiRestoreSelectionMode::Brush && m_maskDevice && !m_maskBounds.isEmpty()) {
            m_boxRect = m_maskBounds;
            m_maskDevice.reset();
            m_maskBounds = QRect();
            m_cachedClusters.clear();
        }
        m_eraseMode = false;
    } else if (mode == AiRestoreSelectionMode::EraseResult) {
        m_eraseMode = false;
    }

    m_selectionMode = mode;
    m_dragging = false;
    m_boxDragKind = BoxDragKind::None;
    m_hasLastStrokeEnd = false;
    emit parametersChanged();
    if (hadMaskBefore || hasMask()) {
        emit maskChanged();
    }
    emit overlayUpdated();
}

void AiRestoreTool::setRestoreIntent(ai::RestoreIntent intent)
{
    if (m_restoreIntent == intent) {
        return;
    }
    m_restoreIntent = intent;
    emit parametersChanged();
}

void AiRestoreTool::setDiameter(int px)
{
    const int clamped = std::clamp(px, 5, 500);
    if (m_diameter == clamped) {
        return;
    }
    m_diameter = clamped;
    m_brushMaskDirty = true;
    m_eraseResultBrushDirty = true;
    emit parametersChanged();
    emit overlayUpdated();
}

void AiRestoreTool::setHardness(int percent)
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

void AiRestoreTool::setSpacing(int percent)
{
    const int clamped = std::clamp(percent, 1, 100);
    if (m_spacing == clamped) {
        return;
    }
    m_spacing = clamped;
    emit parametersChanged();
}

void AiRestoreTool::setEraseMode(bool enabled)
{
    if (enabled && m_selectionMode != AiRestoreSelectionMode::Brush) {
        setSelectionMode(AiRestoreSelectionMode::Brush);
    }
    if (m_eraseMode == enabled) {
        return;
    }
    m_eraseMode = enabled;
    emit parametersChanged();
    emit overlayUpdated();
}

void AiRestoreTool::setFeatherRadius(int px)
{
    const int clamped = std::clamp(px, 0, 32);
    if (m_featherRadius == clamped) {
        return;
    }
    m_featherRadius = clamped;
    emit parametersChanged();
}

void AiRestoreTool::setOpacity(int percent)
{
    const int clamped = std::clamp(percent, 1, 100);
    if (m_opacity == clamped) {
        return;
    }
    m_opacity = clamped;
    emit parametersChanged();
}

void AiRestoreTool::setSeamlessColorMatch(bool enabled)
{
    if (m_seamlessColorMatch == enabled) {
        return;
    }
    m_seamlessColorMatch = enabled;
    emit parametersChanged();
}

void AiRestoreTool::setOutputToNewLayer(bool enabled)
{
    if (m_outputToNewLayer == enabled) {
        return;
    }
    m_outputToNewLayer = enabled;
    emit parametersChanged();
}

void AiRestoreTool::setCustomPrompt(const QString& prompt)
{
    if (m_customPrompt == prompt) {
        return;
    }
    m_customPrompt = prompt;
    emit parametersChanged();
}

void AiRestoreTool::setResultLayerId(const QUuid& layerId)
{
    if (m_resultLayerId == layerId) {
        return;
    }
    if (m_comparingOriginal) {
        setComparingOriginal(false);
    }
    m_resultLayerId = layerId;
    if (m_resultLayerId.isNull() && m_selectionMode == AiRestoreSelectionMode::EraseResult) {
        m_selectionMode = AiRestoreSelectionMode::Box;
    }
    emit parametersChanged();
    emit overlayUpdated();
}

void AiRestoreTool::setComparingOriginal(bool active)
{
    const bool next = active && !m_resultLayerId.isNull();
    if (m_comparingOriginal == next) {
        return;
    }
    m_comparingOriginal = next;
    emit compareOriginalChanged(m_comparingOriginal);
    emit overlayUpdated();
}

QRect AiRestoreTool::computeExpandedContextRoi(
    const QRect& targetBounds,
    const QSize& canvasSize,
    AiRestoreSelectionMode mode)
{
    const QRect canvasRect(QPoint(0, 0), canvasSize);
    const QRect clampedMask = targetBounds.intersected(canvasRect);
    if (clampedMask.isEmpty() || canvasRect.isEmpty()) {
        return {};
    }

    const int maskW = clampedMask.width();
    const int maskH = clampedMask.height();
    const int maskSpan = std::max(maskW, maskH);

    int pad = 240;
    if (mode == AiRestoreSelectionMode::Box) {
        if (maskSpan < 100) {
            pad = std::max(180, static_cast<int>(std::lround(static_cast<double>(maskSpan) * 1.6)));
        } else if (maskSpan <= 1800) {
            pad = std::clamp(static_cast<int>(std::lround(static_cast<double>(maskSpan) * 0.45)), 160, 448);
        } else {
            pad = std::clamp(static_cast<int>(std::lround(static_cast<double>(maskSpan) * 0.25)), 192, 448);
        }
    } else {
        if (maskSpan < 80) {
            pad = std::max(240, static_cast<int>(std::lround(static_cast<double>(maskSpan) * 2.5)));
        } else if (maskSpan <= 1800) {
            pad = std::clamp(static_cast<int>(std::lround(static_cast<double>(maskSpan) * 0.75)), 240, 512);
        } else {
            pad = std::clamp(static_cast<int>(std::lround(static_cast<double>(maskSpan) * 0.35)), 256, 512);
        }
    }

    int targetW = std::min(canvasRect.width(), maskW + pad * 2);
    int targetH = std::min(canvasRect.height(), maskH + pad * 2);

    constexpr std::int64_t kSeedreamMinPixels = 921600LL;
    constexpr double kNativeTargetPixels = 1048576.0; // 1024 * 1024
    const std::int64_t curArea = static_cast<std::int64_t>(targetW) * static_cast<std::int64_t>(targetH);
    const std::int64_t canvasArea = static_cast<std::int64_t>(canvasRect.width())
        * static_cast<std::int64_t>(canvasRect.height());
    if (maskSpan >= 80 && curArea < kSeedreamMinPixels && canvasArea >= kSeedreamMinPixels) {
        const double grow = std::sqrt(kNativeTargetPixels / static_cast<double>(std::max<std::int64_t>(1, curArea)));
        targetW = std::min(canvasRect.width(), static_cast<int>(std::ceil(static_cast<double>(targetW) * grow)));
        targetH = std::min(canvasRect.height(), static_cast<int>(std::ceil(static_cast<double>(targetH) * grow)));
        while (static_cast<std::int64_t>(targetW) * static_cast<std::int64_t>(targetH) < kSeedreamMinPixels
               && (targetW < canvasRect.width() || targetH < canvasRect.height())) {
            if (targetW <= targetH && targetW < canvasRect.width()) {
                targetW = std::min(canvasRect.width(), targetW + 16);
            } else if (targetH < canvasRect.height()) {
                targetH = std::min(canvasRect.height(), targetH + 16);
            } else {
                targetW = std::min(canvasRect.width(), targetW + 16);
            }
        }
    }

    auto snap16InCanvas = [](int val, int minNeeded, int limit) {
        if (limit < 16) {
            return std::min(val, limit);
        }
        const int up = ((val + 15) / 16) * 16;
        if (up <= limit) {
            return up;
        }
        const int down = (limit / 16) * 16;
        if (down >= minNeeded && down >= 16) {
            return down;
        }
        return std::min(val, limit);
    };
    targetW = snap16InCanvas(targetW, maskW, canvasRect.width());
    targetH = snap16InCanvas(targetH, maskH, canvasRect.height());

    int left = clampedMask.center().x() - targetW / 2;
    int top = clampedMask.center().y() - targetH / 2;
    if (left < 0) {
        left = 0;
    } else if (left + targetW > canvasRect.width()) {
        left = canvasRect.width() - targetW;
    }
    if (top < 0) {
        top = 0;
    } else if (top + targetH > canvasRect.height()) {
        top = canvasRect.height() - targetH;
    }

    return QRect(left, top, targetW, targetH).intersected(canvasRect);
}

QRect AiRestoreTool::computeMediumContextRoi(const QRect& roiRect, const QSize& canvasSize)
{
    const QRect canvasRect(QPoint(0, 0), canvasSize);
    const QRect clampedRoi = roiRect.intersected(canvasRect);
    if (clampedRoi.isEmpty() || canvasRect.isEmpty()) {
        return {};
    }

    const double roiArea = static_cast<double>(clampedRoi.width()) * static_cast<double>(clampedRoi.height());
    const double canvasArea = static_cast<double>(canvasRect.width()) * static_cast<double>(canvasRect.height());
    if (canvasArea <= roiArea * 1.45) {
        return {};
    }

    constexpr double kExpandFactor = 3.5;
    constexpr double kMaxAspect = 2.5;

    int ctxW = std::min(canvasRect.width(), static_cast<int>(std::lround(clampedRoi.width() * kExpandFactor)));
    int ctxH = std::min(canvasRect.height(), static_cast<int>(std::lround(clampedRoi.height() * kExpandFactor)));
    ctxW = std::max(ctxW, clampedRoi.width());
    ctxH = std::max(ctxH, clampedRoi.height());

    if (static_cast<double>(ctxW) > static_cast<double>(ctxH) * kMaxAspect) {
        ctxW = std::max(clampedRoi.width(), static_cast<int>(std::lround(static_cast<double>(ctxH) * kMaxAspect)));
    } else if (static_cast<double>(ctxH) > static_cast<double>(ctxW) * kMaxAspect) {
        ctxH = std::max(clampedRoi.height(), static_cast<int>(std::lround(static_cast<double>(ctxW) * kMaxAspect)));
    }

    ctxW = std::min(ctxW, canvasRect.width());
    ctxH = std::min(ctxH, canvasRect.height());

    int left = clampedRoi.center().x() - ctxW / 2;
    int top = clampedRoi.center().y() - ctxH / 2;
    left = std::clamp(left, 0, std::max(0, canvasRect.width() - ctxW));
    top = std::clamp(top, 0, std::max(0, canvasRect.height() - ctxH));

    QRect ctxRect(left, top, ctxW, ctxH);
    if (!ctxRect.contains(clampedRoi)) {
        ctxRect = ctxRect.united(clampedRoi).intersected(canvasRect);
    }

    const double ctxArea = static_cast<double>(ctxRect.width()) * static_cast<double>(ctxRect.height());
    if (ctxArea <= roiArea * 1.25) {
        return {};
    }
    return ctxRect;
}

std::vector<QRect> AiRestoreTool::computeMaskClusters(
    const core::PaintDevice& maskDevice,
    const QRect& maskBounds,
    const QSize& canvasSize,
    int mergeGapPx,
    int maxMergedSpanPx)
{
    std::vector<QRect> result;
    const QRect canvasRect(QPoint(0, 0), canvasSize);
    const QRect bounds = maskBounds.intersected(canvasRect);
    if (bounds.isEmpty() || maskDevice.allocatedTileCount() == 0U) {
        return result;
    }

    const std::int64_t area = static_cast<std::int64_t>(bounds.width()) * static_cast<std::int64_t>(bounds.height());
    constexpr std::int64_t kDirectMaxArea = 4LL * 1024LL * 1024LL; // 4MP 内直接 1:1 像素连通域分析

    if (area <= kDirectMaxArea) {
        const int w = bounds.width();
        const int h = bounds.height();
        std::vector<std::uint8_t> buf(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
        maskDevice.readRect(bounds, buf.data(), w);
        const std::vector<algo::MaskClusterBox> boxes = algo::clusterPaintedMaskComponents(
            buf.data(), w, h, mergeGapPx, maxMergedSpanPx);
        result.reserve(boxes.size());
        for (const algo::MaskClusterBox& b : boxes) {
            const QRect r = QRect(bounds.left() + b.x, bounds.top() + b.y, b.width, b.height).intersected(canvasRect);
            if (!r.isEmpty()) {
                result.push_back(r);
            }
        }
        return result;
    }

    // 1GB 大图快路径：仅遍历已分配的非空 64x64 分块映射到 <= 1024px 粗网格，毫秒级完成连通域聚类（< 1MB 内存）
    const int maxSide = std::max(bounds.width(), bounds.height());
    const double scale = 1024.0 / static_cast<double>(maxSide);
    const int gridW = std::max(16, static_cast<int>(std::ceil(static_cast<double>(bounds.width()) * scale)));
    const int gridH = std::max(16, static_cast<int>(std::ceil(static_cast<double>(bounds.height()) * scale)));
    std::vector<std::uint8_t> grid(static_cast<std::size_t>(gridW) * static_cast<std::size_t>(gridH), 0);

    const core::TileCoord startTile = core::PaintDevice::pixelToTile(bounds.left(), bounds.top());
    const core::TileCoord endTile = core::PaintDevice::pixelToTile(bounds.right(), bounds.bottom());
    for (int ty = startTile.y; ty <= endTile.y; ++ty) {
        for (int tx = startTile.x; tx <= endTile.x; ++tx) {
            auto tile = maskDevice.tileForRead(core::TileCoord{tx, ty});
            if (!tile) {
                continue;
            }
            const std::uint8_t* data = tile->data();
            const int baseX = tx * core::kTileSize;
            const int baseY = ty * core::kTileSize;
            for (int ly = 0; ly < core::kTileSize; ++ly) {
                const int py = baseY + ly;
                if (py < bounds.top() || py > bounds.bottom()) {
                    continue;
                }
                const int gy = std::clamp(static_cast<int>(std::floor((py - bounds.top()) * scale)), 0, gridH - 1);
                const std::uint8_t* row = data + static_cast<std::size_t>(ly) * core::kTileSize;
                std::uint8_t* gRow = grid.data() + static_cast<std::size_t>(gy) * static_cast<std::size_t>(gridW);
                for (int lx = 0; lx < core::kTileSize; ++lx) {
                    if (row[lx] == 0) {
                        continue;
                    }
                    const int px = baseX + lx;
                    if (px < bounds.left() || px > bounds.right()) {
                        continue;
                    }
                    const int gx = std::clamp(static_cast<int>(std::floor((px - bounds.left()) * scale)), 0, gridW - 1);
                    gRow[gx] = 255;
                }
            }
        }
    }

    const int scaledGap = std::max(1, static_cast<int>(std::lround(static_cast<double>(mergeGapPx) * scale)));
    const int scaledMaxSpan = std::max(16, static_cast<int>(std::lround(static_cast<double>(maxMergedSpanPx) * scale)));
    const std::vector<algo::MaskClusterBox> roughBoxes = algo::clusterPaintedMaskComponents(
        grid.data(), gridW, gridH, scaledGap, scaledMaxSpan);

    const double invScale = 1.0 / scale;
    const int padRefine = std::max(2, static_cast<int>(std::ceil(invScale)) + 1);
    result.reserve(roughBoxes.size());

    for (const algo::MaskClusterBox& rb : roughBoxes) {
        const QRect approx = QRect(
            bounds.left() + static_cast<int>(std::floor(rb.x * invScale)) - padRefine,
            bounds.top() + static_cast<int>(std::floor(rb.y * invScale)) - padRefine,
            static_cast<int>(std::ceil(rb.width * invScale)) + padRefine * 2,
            static_cast<int>(std::ceil(rb.height * invScale)) + padRefine * 2).intersected(bounds);
        if (approx.isEmpty()) {
            continue;
        }
        // 在命中的稀疏分块内精化每个分块的精确像素包围盒
        const core::TileCoord ts = core::PaintDevice::pixelToTile(approx.left(), approx.top());
        const core::TileCoord te = core::PaintDevice::pixelToTile(approx.right(), approx.bottom());
        int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
        for (int ty = ts.y; ty <= te.y; ++ty) {
            for (int tx = ts.x; tx <= te.x; ++tx) {
                auto tile = maskDevice.tileForRead(core::TileCoord{tx, ty});
                if (!tile) {
                    continue;
                }
                const std::uint8_t* data = tile->data();
                const int bx = tx * core::kTileSize;
                const int by = ty * core::kTileSize;
                for (int ly = 0; ly < core::kTileSize; ++ly) {
                    const int py = by + ly;
                    if (py < approx.top() || py > approx.bottom()) {
                        continue;
                    }
                    const std::uint8_t* row = data + static_cast<std::size_t>(ly) * core::kTileSize;
                    for (int lx = 0; lx < core::kTileSize; ++lx) {
                        const int px = bx + lx;
                        if (px < approx.left() || px > approx.right() || row[lx] == 0) {
                            continue;
                        }
                        minX = std::min(minX, px);
                        minY = std::min(minY, py);
                        maxX = std::max(maxX, px);
                        maxY = std::max(maxY, py);
                    }
                }
            }
        }
        if (minX <= maxX && minY <= maxY) {
            result.push_back(QRect(QPoint(minX, minY), QPoint(maxX, maxY)).intersected(canvasRect));
        }
    }
    return result;
}

bool AiRestoreTool::hasMask() const noexcept
{
    if (m_selectionMode == AiRestoreSelectionMode::Box) {
        return !m_boxRect.isEmpty();
    }
    if (m_selectionMode == AiRestoreSelectionMode::Brush) {
        return m_maskDevice && !m_maskBounds.isEmpty();
    }
    return false;
}

QRect AiRestoreTool::maskBounds() const noexcept
{
    if (m_selectionMode == AiRestoreSelectionMode::Box) {
        return m_boxRect;
    }
    if (m_selectionMode == AiRestoreSelectionMode::Brush) {
        return m_maskBounds;
    }
    return QRect();
}

std::shared_ptr<core::PaintDevice> AiRestoreTool::buildMaskDeviceFromRect(const QRect& rect)
{
    if (!rect.isValid() || rect.isEmpty()) {
        return nullptr;
    }
    auto dev = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
    const int w = rect.width();
    const int h = rect.height();
    std::vector<std::uint8_t> solid(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 255);
    dev->writeRect(rect, solid.data(), w);
    return dev;
}

std::shared_ptr<core::PaintDevice> AiRestoreTool::maskDeviceSnapshot() const
{
    if (m_selectionMode == AiRestoreSelectionMode::Box) {
        return buildMaskDeviceFromRect(m_boxRect);
    }
    if (m_selectionMode == AiRestoreSelectionMode::Brush) {
        return m_maskDevice ? m_maskDevice->cloneShallow() : nullptr;
    }
    return nullptr;
}

void AiRestoreTool::clearMask()
{
    const bool hadMask = hasMask();
    m_dragging = false;
    m_boxDragKind = BoxDragKind::None;
    m_boxRect = QRect();
    m_maskDevice.reset();
    m_maskBounds = QRect();
    m_cachedClusters.clear();
    m_hasLastStrokeEnd = false;
    m_statusHint.clear();
    if (hadMask) {
        emit maskChanged();
    }
    emit overlayUpdated();
}

void AiRestoreTool::clearLastMask()
{
    const bool hadLast = hasLastMask();
    m_lastSelection = SavedSelection{};
    if (hadLast) {
        emit maskChanged();
    }
}

void AiRestoreTool::stashMaskAndHide()
{
    if (hasMask()) {
        m_lastSelection.valid = true;
        m_lastSelection.mode = m_selectionMode;
        m_lastSelection.boxRect = m_boxRect;
        m_lastSelection.maskDevice = m_maskDevice ? m_maskDevice->cloneShallow() : nullptr;
        m_lastSelection.maskBounds = m_maskBounds;
    }
    clearMask();
}

bool AiRestoreTool::hasLastMask() const noexcept
{
    if (!m_lastSelection.valid) {
        return false;
    }
    if (m_lastSelection.mode == AiRestoreSelectionMode::Box) {
        return !m_lastSelection.boxRect.isEmpty();
    }
    return m_lastSelection.maskDevice && !m_lastSelection.maskBounds.isEmpty();
}

bool AiRestoreTool::restoreLastMask()
{
    if (m_busy || !hasLastMask()) {
        return false;
    }
    m_selectionMode = m_lastSelection.mode;
    if (m_selectionMode == AiRestoreSelectionMode::Box) {
        m_boxRect = m_lastSelection.boxRect;
        m_maskDevice.reset();
        m_maskBounds = QRect();
        m_cachedClusters.clear();
        m_eraseMode = false;
    } else {
        m_boxRect = QRect();
        m_maskDevice = m_lastSelection.maskDevice ? m_lastSelection.maskDevice->cloneShallow() : nullptr;
        m_maskBounds = m_lastSelection.maskBounds;
        m_cachedClusters.clear();
    }
    m_dragging = false;
    m_boxDragKind = BoxDragKind::None;
    m_statusHint.clear();
    emit parametersChanged();
    emit maskChanged();
    emit overlayUpdated();
    return true;
}

bool AiRestoreTool::loadMaskFromDocumentSelection(const doc::Document& doc)
{
    if (m_busy || !doc.selection() || doc.selection()->isEmpty() || !doc.selection()->alphaDevice()) {
        return false;
    }
    const QRect selBounds = doc.selection()->bounds().intersected(QRect(QPoint(0, 0), doc.canvasSize()));
    if (selBounds.isEmpty()) {
        return false;
    }

    m_selectionMode = AiRestoreSelectionMode::Brush;
    m_eraseMode = false;
    m_boxRect = QRect();
    m_maskDevice = doc.selection()->alphaDevice()->cloneShallow();
    m_maskBounds = selBounds;
    refreshCachedClusters(doc.canvasSize());
    m_hasLastStrokeEnd = false;
    m_statusHint.clear();
    emit parametersChanged();
    emit maskChanged();
    emit overlayUpdated();
    return true;
}

void AiRestoreTool::setBusyState(bool busy, const QString& statusText)
{
    m_busy = busy;
    m_busyStatusText = busy ? statusText : QString();
    if (busy) {
        if (m_comparingOriginal) {
            setComparingOriginal(false);
        }
        m_dragging = false;
        m_boxDragKind = BoxDragKind::None;
        m_statusHint.clear();
    }
    emit overlayUpdated();
}

void AiRestoreTool::setStatusHint(const QString& hint)
{
    m_statusHint = hint;
    emit overlayUpdated();
}

void AiRestoreTool::ensureBrushMaskCache()
{
    if (m_brushMaskDirty || m_brushMaskCache.size != m_diameter) {
        m_brushMaskCache = algo::buildRadialBrushMask(m_diameter, static_cast<float>(m_hardness) / 100.0f);
        m_brushMaskDirty = false;
    }
}

void AiRestoreTool::ensureEraseResultBrushCache()
{
    if (m_eraseResultBrushDirty || m_eraseResultBrushCache.size != m_diameter) {
        // 擦回原画采用 50% 柔边画笔，露出底层原画墨线与纸纹时过渡自然无硬边
        m_eraseResultBrushCache = algo::buildRadialBrushMask(m_diameter, 0.50f);
        m_eraseResultBrushDirty = false;
    }
}

void AiRestoreTool::refreshCachedClusters(const QSize& canvasSize)
{
    if (m_maskDevice && !m_maskBounds.isEmpty() && canvasSize.isValid() && !canvasSize.isEmpty()) {
        m_cachedClusters = computeMaskClusters(*m_maskDevice, m_maskBounds, canvasSize);
    } else {
        m_cachedClusters.clear();
    }
}

void AiRestoreTool::recomputeMaskBounds()
{
    if (!m_maskDevice || m_maskDevice->allocatedTileCount() == 0U) {
        m_maskBounds = QRect();
        m_cachedClusters.clear();
        return;
    }

    const QRect tileBounds = m_maskDevice->exactBounds();
    if (tileBounds.isEmpty()) {
        m_maskBounds = QRect();
        m_cachedClusters.clear();
        m_maskDevice.reset();
        return;
    }

    const core::TileCoord startTile = core::PaintDevice::pixelToTile(tileBounds.left(), tileBounds.top());
    const core::TileCoord endTile = core::PaintDevice::pixelToTile(tileBounds.right(), tileBounds.bottom());

    int minX = INT_MAX;
    int minY = INT_MAX;
    int maxX = INT_MIN;
    int maxY = INT_MIN;

    for (int ty = startTile.y; ty <= endTile.y; ++ty) {
        for (int tx = startTile.x; tx <= endTile.x; ++tx) {
            auto tile = m_maskDevice->tileForRead(core::TileCoord{tx, ty});
            if (!tile) {
                continue;
            }
            const std::uint8_t* data = tile->data();
            const int baseX = tx * core::kTileSize;
            const int baseY = ty * core::kTileSize;
            for (int ly = 0; ly < core::kTileSize; ++ly) {
                const std::uint8_t* row = data + static_cast<std::size_t>(ly) * core::kTileSize;
                for (int lx = 0; lx < core::kTileSize; ++lx) {
                    if (row[lx] > 0) {
                        const int px = baseX + lx;
                        const int py = baseY + ly;
                        minX = std::min(minX, px);
                        minY = std::min(minY, py);
                        maxX = std::max(maxX, px);
                        maxY = std::max(maxY, py);
                    }
                }
            }
        }
    }

    if (minX <= maxX && minY <= maxY) {
        m_maskBounds = QRect(QPoint(minX, minY), QPoint(maxX, maxY));
    } else {
        m_maskBounds = QRect();
        m_cachedClusters.clear();
        m_maskDevice.reset();
    }
}

AiRestoreTool::BoxDragKind AiRestoreTool::hitTestBoxHandle(const ToolContext& ctx, const QPointF& canvasPos) const
{
    if (m_boxRect.isEmpty() || !ctx.viewportTransform) {
        return BoxDragKind::None;
    }
    const ViewportTransform* vt = ctx.viewportTransform;
    const QPointF sPos = vt->canvasToScreen(canvasPos);
    const QPointF sTL = vt->canvasToScreen(QPointF(m_boxRect.left(), m_boxRect.top()));
    const QPointF sBR = vt->canvasToScreen(QPointF(m_boxRect.right() + 1, m_boxRect.bottom() + 1));
    const QRectF sRect(sTL, sBR);

    constexpr double kHandleHit = 8.0;
    auto nearPt = [&](const QPointF& p) {
        return std::abs(sPos.x() - p.x()) <= kHandleHit && std::abs(sPos.y() - p.y()) <= kHandleHit;
    };

    if (nearPt(sRect.topLeft())) return BoxDragKind::ResizeTopLeft;
    if (nearPt(sRect.topRight())) return BoxDragKind::ResizeTopRight;
    if (nearPt(sRect.bottomLeft())) return BoxDragKind::ResizeBottomLeft;
    if (nearPt(sRect.bottomRight())) return BoxDragKind::ResizeBottomRight;

    if (sPos.x() >= sRect.left() - kHandleHit && sPos.x() <= sRect.right() + kHandleHit) {
        if (std::abs(sPos.y() - sRect.top()) <= kHandleHit) return BoxDragKind::ResizeTop;
        if (std::abs(sPos.y() - sRect.bottom()) <= kHandleHit) return BoxDragKind::ResizeBottom;
    }
    if (sPos.y() >= sRect.top() - kHandleHit && sPos.y() <= sRect.bottom() + kHandleHit) {
        if (std::abs(sPos.x() - sRect.left()) <= kHandleHit) return BoxDragKind::ResizeLeft;
        if (std::abs(sPos.x() - sRect.right()) <= kHandleHit) return BoxDragKind::ResizeRight;
    }

    if (sRect.contains(sPos)) {
        return BoxDragKind::Move;
    }
    return BoxDragKind::None;
}

void AiRestoreTool::applyDabToMask(const ToolContext& ctx, const QPointF& centerCanvas, bool erase)
{
    if (!ctx.document) {
        return;
    }
    if (!m_maskDevice) {
        if (erase) {
            return;
        }
        m_maskDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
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
    m_maskDevice->readRect(dabRect, existing.data(), w);

    bool anyChanged = false;
    for (int y = 0; y < h; ++y) {
        std::uint8_t* dstRow = existing.data() + static_cast<std::size_t>(y) * w;
        const std::uint8_t* srcRow = m_brushMaskCache.alpha.data()
            + static_cast<std::size_t>(y + offY) * static_cast<std::size_t>(size) + offX;
        for (int x = 0; x < w; ++x) {
            const std::uint8_t brushA = srcRow[x];
            if (brushA == 0) {
                continue;
            }
            const std::uint8_t oldV = dstRow[x];
            std::uint8_t newV = oldV;
            if (erase) {
                const std::uint32_t keep = 255U - brushA;
                newV = static_cast<std::uint8_t>((static_cast<std::uint32_t>(oldV) * keep + 127U) / 255U);
            } else if (brushA > oldV) {
                newV = brushA;
            }
            if (newV != oldV) {
                dstRow[x] = newV;
                anyChanged = true;
            }
        }
    }

    if (!anyChanged) {
        return;
    }

    m_maskDevice->writeRect(dabRect, existing.data(), w);
    if (!erase) {
        m_maskBounds = m_maskBounds.isEmpty() ? dabRect : m_maskBounds.united(dabRect);
    }
}

void AiRestoreTool::applyLineToMask(
    const ToolContext& ctx,
    const QPointF& fromCanvas,
    const QPointF& toCanvas,
    bool erase)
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
        applyDabToMask(ctx, pos, erase);
        d += stepPx;
    }
    m_distanceRemainder = segLen - (d - stepPx);
}

void AiRestoreTool::applyEraseResultLine(
    const ToolContext& ctx,
    const QPointF& fromCanvas,
    const QPointF& toCanvas)
{
    if (!ctx.document || !m_eraseResultSession.has_value()) {
        return;
    }
    ensureEraseResultBrushCache();
    const double dx = toCanvas.x() - fromCanvas.x();
    const double dy = toCanvas.y() - fromCanvas.y();
    const double segLen = std::hypot(dx, dy);
    if (segLen < 1e-4) {
        return;
    }
    const double stepPx = std::max(1.0, static_cast<double>(m_diameter) * 0.18);
    double d = stepPx - m_distanceRemainder;
    while (d <= segLen) {
        const double t = d / segLen;
        const QPointF pos(fromCanvas.x() + dx * t, fromCanvas.y() + dy * t);
        ctx.document->applyEraseDab(*m_eraseResultSession, pos, m_eraseResultBrushCache, 1.0f);
        d += stepPx;
    }
    m_distanceRemainder = segLen - (d - stepPx);
}

void AiRestoreTool::onPointerPress(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers mods)
{
    if (!ctx.document || m_busy) {
        return;
    }

    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (btn != Qt::LeftButton) {
        return;
    }

    if (m_selectionMode == AiRestoreSelectionMode::EraseResult) {
        if (m_comparingOriginal) {
            setComparingOriginal(false);
        }
        if (m_resultLayerId.isNull()) {
            m_statusHint = QStringLiteral("请先以「融合到新建图层」执行一次 AI 修复后再擦回原画");
            emit overlayUpdated();
            return;
        }
        auto session = ctx.document->beginPaintStrokeForLayer(m_resultLayerId);
        if (!session.has_value()) {
            m_statusHint = QStringLiteral("AI 修复结果层已隐藏、锁定或移除，无法擦回原画");
            emit overlayUpdated();
            return;
        }
        m_statusHint.clear();
        m_eraseResultSession = std::move(session);
        m_dragging = true;
        m_distanceRemainder = 0.0;
        ensureEraseResultBrushCache();
        ctx.document->applyEraseDab(*m_eraseResultSession, canvasPos, m_eraseResultBrushCache, 1.0f);
        m_lastDabPos = canvasPos;
        emit overlayUpdated();
        return;
    }

    if (!ctx.document->hasVisibleContent()) {
        m_statusHint = QStringLiteral("当前画布无可见图像内容，请先打开或绘制书画图像");
        emit overlayUpdated();
        return;
    }

    m_statusHint.clear();

    if (m_selectionMode == AiRestoreSelectionMode::Box) {
        const BoxDragKind hit = hitTestBoxHandle(ctx, canvasPos);
        m_dragging = true;
        m_boxDragAnchor = canvasPos;
        m_boxDragInitialRect = m_boxRect;
        if (hit != BoxDragKind::None) {
            m_boxDragKind = hit;
        } else {
            m_boxDragKind = BoxDragKind::Create;
            m_boxRect = makeClampedBoxRect(canvasPos, canvasPos, ctx.document->canvasSize(), false);
            emit maskChanged();
        }
        emit overlayUpdated();
        return;
    }

    m_dragging = true;
    m_dragErasing = m_eraseMode || ((mods & Qt::AltModifier) != 0);
    m_distanceRemainder = 0.0;

    if ((mods & Qt::ShiftModifier) != 0 && m_hasLastStrokeEnd) {
        applyLineToMask(ctx, m_lastStrokeEnd, canvasPos, m_dragErasing);
    } else {
        applyDabToMask(ctx, canvasPos, m_dragErasing);
    }

    m_lastDabPos = canvasPos;
    emit maskChanged();
    emit overlayUpdated();
}

void AiRestoreTool::onPointerMove(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButtons btns,
    Qt::KeyboardModifiers mods)
{
    m_hasHover = true;
    m_hoverCanvasPos = canvasPos;

    if (m_dragging && !m_busy && (btns & Qt::LeftButton) && ctx.document) {
        if (m_selectionMode == AiRestoreSelectionMode::EraseResult) {
            applyEraseResultLine(ctx, m_lastDabPos, canvasPos);
            m_lastDabPos = canvasPos;
        } else if (m_selectionMode == AiRestoreSelectionMode::Box) {
            const QSize canvasSize = ctx.document->canvasSize();
            const int maxX = std::max(0, canvasSize.width() - 1);
            const int maxY = std::max(0, canvasSize.height() - 1);
            const bool square = (mods & Qt::ShiftModifier) != 0;

            if (m_boxDragKind == BoxDragKind::Create) {
                m_boxRect = makeClampedBoxRect(m_boxDragAnchor, canvasPos, canvasSize, square);
            } else if (m_boxDragKind == BoxDragKind::Move) {
                const int dx = static_cast<int>(std::lround(canvasPos.x() - m_boxDragAnchor.x()));
                const int dy = static_cast<int>(std::lround(canvasPos.y() - m_boxDragAnchor.y()));
                const int w = m_boxDragInitialRect.width();
                const int h = m_boxDragInitialRect.height();
                const int nx = std::clamp(m_boxDragInitialRect.left() + dx, 0, std::max(0, canvasSize.width() - w));
                const int ny = std::clamp(m_boxDragInitialRect.top() + dy, 0, std::max(0, canvasSize.height() - h));
                m_boxRect = QRect(nx, ny, w, h);
            } else {
                int l = m_boxDragInitialRect.left();
                int t = m_boxDragInitialRect.top();
                int r = m_boxDragInitialRect.right();
                int b = m_boxDragInitialRect.bottom();
                const int cx = std::clamp(static_cast<int>(std::lround(canvasPos.x())), 0, maxX);
                const int cy = std::clamp(static_cast<int>(std::lround(canvasPos.y())), 0, maxY);

                switch (m_boxDragKind) {
                case BoxDragKind::ResizeTopLeft:     l = cx; t = cy; break;
                case BoxDragKind::ResizeTop:         t = cy; break;
                case BoxDragKind::ResizeTopRight:    r = cx; t = cy; break;
                case BoxDragKind::ResizeRight:       r = cx; break;
                case BoxDragKind::ResizeBottomRight: r = cx; b = cy; break;
                case BoxDragKind::ResizeBottom:      b = cy; break;
                case BoxDragKind::ResizeBottomLeft:  l = cx; b = cy; break;
                case BoxDragKind::ResizeLeft:        l = cx; break;
                default: break;
                }
                if (l > r) std::swap(l, r);
                if (t > b) std::swap(t, b);
                m_boxRect = QRect(QPoint(l, t), QPoint(r, b));
            }
            emit maskChanged();
        } else {
            applyLineToMask(ctx, m_lastDabPos, canvasPos, m_dragErasing);
            m_lastDabPos = canvasPos;
        }
    }

    emit overlayUpdated();
}

void AiRestoreTool::onPointerRelease(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    if (btn != Qt::LeftButton || !m_dragging) {
        return;
    }

    m_dragging = false;

    if (m_selectionMode == AiRestoreSelectionMode::EraseResult) {
        if (m_eraseResultSession.has_value() && ctx.document) {
            ctx.document->commitPaintStroke(*m_eraseResultSession, QStringLiteral("AI 修复局部擦回原画"));
            m_eraseResultSession.reset();
        }
        emit overlayUpdated();
        return;
    }

    if (m_selectionMode == AiRestoreSelectionMode::Box) {
        if (m_boxDragKind == BoxDragKind::Create && (m_boxRect.width() < 4 || m_boxRect.height() < 4)) {
            m_boxRect = QRect();
        }
        m_boxDragKind = BoxDragKind::None;
        emit maskChanged();
        emit overlayUpdated();
        return;
    }

    m_lastStrokeEnd = canvasPos;
    m_hasLastStrokeEnd = true;

    if (m_dragErasing) {
        recomputeMaskBounds();
    }
    if (ctx.document) {
        refreshCachedClusters(ctx.document->canvasSize());
    }
    emit maskChanged();
    emit overlayUpdated();
}

bool AiRestoreTool::onKeyPress(const ToolContext& /*ctx*/, QKeyEvent* event)
{
    if (!event) {
        return false;
    }

    // 按住 \ 键快速对比原图（松开恢复 AI 修复效果）
    if (event->key() == Qt::Key_Backslash && !m_busy && !m_resultLayerId.isNull()) {
        if (!event->isAutoRepeat()) {
            setComparingOriginal(true);
        }
        return true;
    }

    if (event->key() == Qt::Key_Escape) {
        if (m_busy) {
            emit cancelRequested();
            return true;
        }
        if (m_selectionMode == AiRestoreSelectionMode::EraseResult) {
            setSelectionMode(AiRestoreSelectionMode::Box);
            return true;
        }
        if (hasMask()) {
            clearMask();
            return true;
        }
        return false;
    }

    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !m_busy && hasMask()) {
        emit executeRequested();
        return true;
    }

    if (m_selectionMode == AiRestoreSelectionMode::Brush || m_selectionMode == AiRestoreSelectionMode::EraseResult) {
        if (event->key() == Qt::Key_BracketLeft) {
            setDiameter(stepAiBrushDiameter(m_diameter, false));
            return true;
        }
        if (event->key() == Qt::Key_BracketRight) {
            setDiameter(stepAiBrushDiameter(m_diameter, true));
            return true;
        }
    }
    return false;
}

bool AiRestoreTool::onKeyRelease(const ToolContext& /*ctx*/, QKeyEvent* event)
{
    if (!event) {
        return false;
    }
    if (event->key() == Qt::Key_Backslash && !event->isAutoRepeat() && m_comparingOriginal) {
        setComparingOriginal(false);
        return true;
    }
    return false;
}

void AiRestoreTool::paintOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (!ctx.document || !ctx.viewportTransform) {
        return;
    }

    const ViewportTransform* vt = ctx.viewportTransform;
    const double zoom = vt->zoom();

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    if (m_selectionMode == AiRestoreSelectionMode::Box) {
        // 1A. 框选模式：绘制青蓝实线目标框 + 四角手柄 + 自动扩边 AI 上下文虚线框
        if (!m_boxRect.isEmpty()) {
            const QRect expandedRoi = computeExpandedContextRoi(
                m_boxRect, ctx.document->canvasSize(), AiRestoreSelectionMode::Box);
            if (!expandedRoi.isEmpty() && expandedRoi != m_boxRect) {
                const QPointF eTL = vt->canvasToScreen(QPointF(expandedRoi.left(), expandedRoi.top()));
                const QPointF eBR = vt->canvasToScreen(QPointF(expandedRoi.right() + 1, expandedRoi.bottom() + 1));
                painter.setPen(QPen(QColor(110, 195, 255, 165), 1.0, Qt::DashLine));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(QRectF(eTL, eBR));
            }

            const QPointF bTL = vt->canvasToScreen(QPointF(m_boxRect.left(), m_boxRect.top()));
            const QPointF bBR = vt->canvasToScreen(QPointF(m_boxRect.right() + 1, m_boxRect.bottom() + 1));
            const QRectF sBox(bTL, bBR);

            painter.fillRect(sBox, QColor(0, 212, 255, 34));
            painter.setPen(QPen(QColor(0, 0, 0, 180), 3.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(sBox);

            painter.setPen(QPen(QColor(0x4A, 0xD8, 0xFF), 1.6));
            painter.drawRect(sBox);

            constexpr double kHandleHalf = 4.0;
            const QPointF corners[4] = {sBox.topLeft(), sBox.topRight(), sBox.bottomLeft(), sBox.bottomRight()};
            painter.setPen(QPen(QColor(18, 24, 32), 1.2));
            painter.setBrush(QColor(0x66, 0xE2, 0xFF));
            for (const QPointF& pt : corners) {
                painter.drawRect(QRectF(pt.x() - kHandleHalf, pt.y() - kHandleHalf, kHandleHalf * 2.0, kHandleHalf * 2.0));
            }

            const QString dimText = QStringLiteral("%1 × %2 px").arg(m_boxRect.width()).arg(m_boxRect.height());
            QFont f = painter.font();
            f.setPointSize(8);
            painter.setFont(f);
            const QFontMetrics fm(f);
            const QRect tr = fm.boundingRect(dimText);
            const QRectF tagRect(sBox.left(), std::max(4.0, sBox.top() - tr.height() - 8.0), tr.width() + 12.0, tr.height() + 4.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(16, 24, 34, 210));
            painter.drawRoundedRect(tagRect, 3.0, 3.0);
            painter.setPen(QColor(200, 238, 255));
            painter.drawText(tagRect, Qt::AlignCenter, dimText);
        }
    } else if (m_selectionMode == AiRestoreSelectionMode::Brush) {
        // 1B. 涂抹模式：渲染半透明绯红蒙版覆盖层 + 多连通域分块 ROI 虚线框
        if (m_maskDevice && !m_maskBounds.isEmpty()) {
            const QRect vpRect = painter.viewport();
            const QPointF cTopLeft = vt->screenToCanvas(QPointF(vpRect.left(), vpRect.top()));
            const QPointF cBotRight = vt->screenToCanvas(QPointF(vpRect.right() + 1, vpRect.bottom() + 1));
            const QRect visibleCanvas(
                static_cast<int>(std::floor(cTopLeft.x())) - 1,
                static_cast<int>(std::floor(cTopLeft.y())) - 1,
                static_cast<int>(std::ceil(cBotRight.x() - cTopLeft.x())) + 3,
                static_cast<int>(std::ceil(cBotRight.y() - cTopLeft.y())) + 3);

            const QRect drawRect = m_maskBounds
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

                auto encodeOverlayPixel = [](std::uint32_t m) -> std::uint32_t {
                    const std::uint32_t a = (m * 145U + 127U) / 255U;
                    const std::uint32_t r = (a * 226U + 127U) / 255U;
                    const std::uint32_t g = (a * 62U + 127U) / 255U;
                    const std::uint32_t b = (a * 102U + 127U) / 255U;
                    return (a << 24U) | (r << 16U) | (g << 8U) | b;
                };

                if (step == 1) {
                    std::vector<std::uint8_t> alphaBuf(static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh), 0);
                    m_maskDevice->readRect(drawRect, alphaBuf.data(), rw);
                    for (int y = 0; y < rh; ++y) {
                        auto* dstLine = reinterpret_cast<std::uint32_t*>(previewImg.scanLine(y));
                        const std::uint8_t* srcLine = alphaBuf.data() + static_cast<std::size_t>(y) * rw;
                        for (int x = 0; x < rw; ++x) {
                            if (srcLine[x] > 0) {
                                dstLine[x] = encodeOverlayPixel(srcLine[x]);
                            }
                        }
                    }
                } else {
                    for (int oy = 0; oy < outH; ++oy) {
                        const int cy = std::min(drawRect.top() + oy * step, drawRect.bottom());
                        auto* dstLine = reinterpret_cast<std::uint32_t*>(previewImg.scanLine(oy));
                        for (int ox = 0; ox < outW; ++ox) {
                            const int cx = std::min(drawRect.left() + ox * step, drawRect.right());
                            const core::TileCoord tc = core::PaintDevice::pixelToTile(cx, cy);
                            auto tile = m_maskDevice->tileForRead(tc);
                            if (!tile) {
                                continue;
                            }
                            const int lx = cx - tc.x * core::kTileSize;
                            const int ly = cy - tc.y * core::kTileSize;
                            const std::uint32_t m = tile->data()[static_cast<std::size_t>(ly) * core::kTileSize + lx];
                            if (m > 0U) {
                                dstLine[ox] = encodeOverlayPixel(m);
                            }
                        }
                    }
                }

                const QPointF sTL = vt->canvasToScreen(QPointF(drawRect.left(), drawRect.top()));
                const QPointF sBR = vt->canvasToScreen(QPointF(drawRect.right() + 1, drawRect.bottom() + 1));
                painter.setRenderHint(QPainter::SmoothPixmapTransform, zoom < 2.0);
                painter.drawImage(QRectF(sTL, sBR), previewImg);
            }

            if (m_cachedClusters.size() > 1U) {
                QFont f = painter.font();
                f.setPointSize(8);
                painter.setFont(f);
                for (std::size_t ci = 0; ci < m_cachedClusters.size(); ++ci) {
                    const QRect& cluster = m_cachedClusters[ci];
                    const QRect expandedRoi = computeExpandedContextRoi(
                        cluster, ctx.document->canvasSize(), AiRestoreSelectionMode::Brush);
                    if (expandedRoi.isEmpty()) {
                        continue;
                    }
                    const QPointF eTL = vt->canvasToScreen(QPointF(expandedRoi.left(), expandedRoi.top()));
                    const QPointF eBR = vt->canvasToScreen(QPointF(expandedRoi.right() + 1, expandedRoi.bottom() + 1));
                    painter.setPen(QPen(QColor(110, 195, 255, 175), 1.0, Qt::DashLine));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawRect(QRectF(eTL, eBR));

                    const QPointF cTL = vt->canvasToScreen(QPointF(cluster.left(), cluster.top()));
                    const QRectF numTag(cTL.x(), std::max(4.0, cTL.y() - 18.0), 26.0, 16.0);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(QColor(22, 36, 52, 220));
                    painter.drawRoundedRect(numTag, 3.0, 3.0);
                    painter.setPen(QColor(195, 232, 255));
                    painter.drawText(numTag, Qt::AlignCenter, QStringLiteral("#%1").arg(ci + 1U));
                }
            } else {
                const QRect expandedRoi = computeExpandedContextRoi(
                    m_maskBounds, ctx.document->canvasSize(), AiRestoreSelectionMode::Brush);
                if (!expandedRoi.isEmpty() && expandedRoi != m_maskBounds) {
                    const QPointF eTL = vt->canvasToScreen(QPointF(expandedRoi.left(), expandedRoi.top()));
                    const QPointF eBR = vt->canvasToScreen(QPointF(expandedRoi.right() + 1, expandedRoi.bottom() + 1));
                    painter.setPen(QPen(QColor(110, 195, 255, 175), 1.0, Qt::DashLine));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawRect(QRectF(eTL, eBR));
                }
            }
        }

        // 涂抹模式绘制画笔光标
        if (m_hasHover && !m_busy) {
            const QPointF sPos = vt->canvasToScreen(m_hoverCanvasPos);
            const double sRadius = std::max(3.0, static_cast<double>(m_diameter) * 0.5 * zoom);
            const bool erasingNow = m_eraseMode || ((QGuiApplication::keyboardModifiers() & Qt::AltModifier) != 0);

            painter.setPen(QPen(QColor(0, 0, 0, 200), 2.2));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(sPos, sRadius, sRadius);

            painter.setPen(QPen(erasingNow ? QColor(0x52, 0xC4, 0xFF) : QColor(0xFF, 0x8A, 0xA6), 1.3));
            painter.drawEllipse(sPos, sRadius, sRadius);
        }
    } else if (m_selectionMode == AiRestoreSelectionMode::EraseResult) {
        // 1C. 局部擦回原画模式：绘制琥珀/青绿双环柔边橡皮光标
        if (m_hasHover && !m_busy) {
            const QPointF sPos = vt->canvasToScreen(m_hoverCanvasPos);
            const double sRadius = std::max(3.0, static_cast<double>(m_diameter) * 0.5 * zoom);

            painter.setPen(QPen(QColor(0, 0, 0, 210), 2.4));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(sPos, sRadius, sRadius);

            painter.setPen(QPen(QColor(0x7C, 0xE6, 0xA6), 1.5, Qt::DashLine));
            painter.drawEllipse(sPos, sRadius, sRadius);
        }
    }

    // 3. 顶部状态提示胶囊（优先显示：对比原图中 / 推理进度 / 异常提示 / 擦回模式提示）
    QString banner;
    bool isInfoBlue = false;
    if (m_comparingOriginal) {
        banner = QStringLiteral("正在对比原图（松开 \\ 键或按钮恢复 AI 修复效果）");
        isInfoBlue = true;
    } else if (m_busy) {
        banner = m_busyStatusText;
        isInfoBlue = true;
    } else if (!m_statusHint.isEmpty()) {
        banner = m_statusHint;
    } else if (m_selectionMode == AiRestoreSelectionMode::EraseResult) {
        banner = QStringLiteral("擦回原画模式：涂抹即可柔边擦除 AI 修复层局部、露出底层原画（[ / ] 调笔刷，Esc 退出）");
        isInfoBlue = true;
    }

    if (!banner.isEmpty()) {
        QFont font = painter.font();
        font.setPointSize(9);
        painter.setFont(font);
        const QFontMetrics fm(font);
        const QRect tr = fm.boundingRect(banner);
        const QRectF badge(12.0, 12.0, tr.width() + 22.0, tr.height() + 10.0);
        painter.setPen(QPen(isInfoBlue ? QColor(0x52, 0x94, 0xE2) : QColor(0xE0, 0x90, 0x40), 1.0));
        painter.setBrush(isInfoBlue ? QColor(20, 30, 44, 232) : QColor(28, 24, 20, 224));
        painter.drawRoundedRect(badge, 4.0, 4.0);
        painter.setPen(isInfoBlue ? QColor(215, 235, 255) : QColor(245, 225, 200));
        painter.drawText(badge, Qt::AlignCenter, banner);
    }

    painter.restore();
}

} // namespace yh::editor
