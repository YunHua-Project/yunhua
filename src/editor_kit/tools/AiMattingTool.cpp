#include "editor_kit/tools/AiMattingTool.h"

#include "algo/matting/AlphaMattingOps.h"
#include "document/Document.h"
#include "editor_kit/canvas/ViewportTransform.h"

#include <QKeyEvent>
#include <QPainter>
#include <QPen>
#include <QPixmap>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yh::editor {

namespace {

constexpr double kBoxDragThresholdScreenPx = 6.0;

QBrush createCheckerboardBrush()
{
    static QBrush s_brush = []() {
        QPixmap tile(16, 16);
        tile.fill(QColor(210, 210, 210));
        QPainter p(&tile);
        p.fillRect(0, 0, 8, 8, QColor(158, 158, 158));
        p.fillRect(8, 8, 8, 8, QColor(158, 158, 158));
        return QBrush(tile);
    }();
    return s_brush;
}

QRect clampRectToCanvas(const QRect& r, const QSize& canvasSize)
{
    return r.intersected(QRect(QPoint(0, 0), canvasSize));
}

QPointF clampPointToCanvas(const QPointF& p, const QSize& canvasSize)
{
    const double maxX = std::max(0.0, static_cast<double>(canvasSize.width()) - 0.001);
    const double maxY = std::max(0.0, static_cast<double>(canvasSize.height()) - 0.001);
    return QPointF(std::clamp(p.x(), 0.0, maxX), std::clamp(p.y(), 0.0, maxY));
}

QRect makeNormalizedCanvasRect(const QPointF& a, const QPointF& b, const QSize& canvasSize)
{
    const int x1 = static_cast<int>(std::floor(std::min(a.x(), b.x())));
    const int y1 = static_cast<int>(std::floor(std::min(a.y(), b.y())));
    const int x2 = static_cast<int>(std::ceil(std::max(a.x(), b.x())));
    const int y2 = static_cast<int>(std::ceil(std::max(a.y(), b.y())));
    return clampRectToCanvas(QRect(QPoint(x1, y1), QPoint(std::max(x1, x2), std::max(y1, y2))), canvasSize);
}

} // namespace

AiMattingTool::AiMattingTool(QObject* parent)
    : QObject(parent)
{
}

QCursor AiMattingTool::hoverCursor(const ToolContext& /*ctx*/, const QPointF& /*canvasPos*/) const
{
    if (m_busy) {
        return Qt::WaitCursor;
    }
    if (m_interactionMode == AiMattingInteractionMode::KeepBrush
        || m_interactionMode == AiMattingInteractionMode::EraseBrush) {
        return Qt::BlankCursor;
    }
    return Qt::CrossCursor;
}

void AiMattingTool::onActivate(const ToolContext& /*ctx*/)
{
    emit overlayUpdated();
}

void AiMattingTool::onDeactivate(const ToolContext& /*ctx*/)
{
    m_promptDragging = false;
    m_promptIsBoxDrag = false;
    m_liveDragBoxCanvas = QRect();
    m_brushDragging = false;
    m_hasHover = false;
    if (m_comparingOriginal) {
        setComparingOriginal(false);
    }
    emit overlayUpdated();
}

void AiMattingTool::setInteractionMode(AiMattingInteractionMode mode)
{
    if (m_interactionMode == mode) {
        return;
    }
    m_interactionMode = mode;
    m_promptDragging = false;
    m_promptIsBoxDrag = false;
    m_liveDragBoxCanvas = QRect();
    m_brushDragging = false;
    emit parametersChanged();
    emit overlayUpdated();
}

void AiMattingTool::setPreviewMode(algo::MattingPreviewMode mode)
{
    if (m_previewMode == mode) {
        return;
    }
    m_previewMode = mode;
    if (m_hasPreview) {
        rebuildPreviewImages();
    }
    emit parametersChanged();
    emit overlayUpdated();
}

void AiMattingTool::setOutputMode(algo::MattingOutputMode mode)
{
    if (m_outputMode == mode) {
        return;
    }
    m_outputMode = mode;
    emit parametersChanged();
}

void AiMattingTool::setEdgeRefineStrength(int percent)
{
    const int clamped = std::clamp(percent, 0, 100);
    if (m_refineParams.edgeRefineStrength == clamped) {
        return;
    }
    m_refineParams.edgeRefineStrength = clamped;
    emit parametersChanged();
    emit refineParamsChanged();
}

void AiMattingTool::setExpandShrinkPx(int px)
{
    const int clamped = std::clamp(px, -10, 10);
    if (m_refineParams.expandShrinkPx == clamped) {
        return;
    }
    m_refineParams.expandShrinkPx = clamped;
    emit parametersChanged();
    emit refineParamsChanged();
}

void AiMattingTool::setFeatherRadiusPx(int px)
{
    const int clamped = std::clamp(px, 0, 20);
    if (m_refineParams.featherRadiusPx == clamped) {
        return;
    }
    m_refineParams.featherRadiusPx = clamped;
    emit parametersChanged();
    emit refineParamsChanged();
}

void AiMattingTool::setDecontaminateEdges(bool enabled)
{
    if (m_refineParams.decontaminateEdges == enabled) {
        return;
    }
    m_refineParams.decontaminateEdges = enabled;
    if (m_hasPreview) {
        rebuildPreviewImages();
    }
    emit parametersChanged();
    emit refineParamsChanged();
    emit overlayUpdated();
}

void AiMattingTool::setMaskVariant(int variant)
{
    const int clamped = std::clamp(variant, -1, 3);
    if (m_refineParams.maskVariant == clamped) {
        return;
    }
    m_refineParams.maskVariant = clamped;
    emit parametersChanged();
    if (hasPrompts()) {
        emit promptsChanged();
    }
}

void AiMattingTool::setBrushDiameter(int px)
{
    const int clamped = std::clamp(px, 4, 300);
    if (m_brushDiameter == clamped) {
        return;
    }
    m_brushDiameter = clamped;
    m_brushMaskDirty = true;
    emit parametersChanged();
    emit overlayUpdated();
}

void AiMattingTool::setComparingOriginal(bool active)
{
    if (m_comparingOriginal == active) {
        return;
    }
    m_comparingOriginal = active;
    emit compareOriginalChanged(active);
    emit overlayUpdated();
}

void AiMattingTool::setBusyState(bool busy, const QString& statusText)
{
    m_busy = busy;
    m_busyStatusText = statusText;
    if (busy) {
        m_promptDragging = false;
        m_promptIsBoxDrag = false;
        m_liveDragBoxCanvas = QRect();
        m_brushDragging = false;
    }
    emit overlayUpdated();
}

void AiMattingTool::clearManualBrushEdits()
{
    if (!m_hasManualEdits && m_manualOverride8.empty()) {
        return;
    }
    if (!m_manualOverride8.empty()) {
        std::fill(m_manualOverride8.begin(), m_manualOverride8.end(), static_cast<std::uint8_t>(128));
    }
    m_hasManualEdits = false;
    emit parametersChanged();
    emit manualBrushEdited();
    emit overlayUpdated();
}

void AiMattingTool::setPreviewData(
    const QRect& roiCanvasRect,
    const QSize& workingSize,
    const std::vector<std::uint8_t>& workingRgb8,
    const std::vector<std::uint8_t>& refinedAlpha8,
    bool preserveManualEdits)
{
    const std::size_t n = static_cast<std::size_t>(std::max(0, workingSize.width()))
        * static_cast<std::size_t>(std::max(0, workingSize.height()));
    if (!roiCanvasRect.isValid() || roiCanvasRect.isEmpty()
        || !workingSize.isValid() || workingSize.isEmpty()
        || workingRgb8.size() != n * 3U
        || refinedAlpha8.size() != n) {
        m_hasPreview = false;
        m_previewRoiCanvas = QRect();
        m_previewWorkingSize = QSize();
        m_previewRgb8.clear();
        m_previewAlpha8.clear();
        m_manualOverride8.clear();
        m_hasManualEdits = false;
        m_redTintImage = QImage();
        m_fgPremulImage = QImage();
        emit parametersChanged();
        emit overlayUpdated();
        return;
    }

    const bool sameGrid = (m_previewRoiCanvas == roiCanvasRect && m_previewWorkingSize == workingSize);
    m_previewRoiCanvas = roiCanvasRect;
    m_previewWorkingSize = workingSize;
    m_previewRgb8 = workingRgb8;
    m_previewAlpha8 = refinedAlpha8;
    m_hasPreview = true;

    if (!preserveManualEdits || !sameGrid || m_manualOverride8.size() != n) {
        m_manualOverride8.assign(n, static_cast<std::uint8_t>(128));
        m_hasManualEdits = false;
    }

    rebuildPreviewImages();
    emit parametersChanged();
    emit overlayUpdated();
}

void AiMattingTool::updateRefinedAlphaOnly(const std::vector<std::uint8_t>& refinedAlpha8)
{
    if (!m_hasPreview || refinedAlpha8.size() != m_previewAlpha8.size()) {
        return;
    }
    m_previewAlpha8 = refinedAlpha8;
    rebuildPreviewImages();
    emit overlayUpdated();
}

void AiMattingTool::undoLastPrompt()
{
    if (!m_prompts.points.empty()) {
        m_prompts.points.pop_back();
    } else if (m_prompts.boxCanvas.isValid() && !m_prompts.boxCanvas.isEmpty()) {
        m_prompts.boxCanvas = QRect();
    } else {
        return;
    }

    if (m_prompts.isEmpty()) {
        m_hasPreview = false;
        m_previewAlpha8.clear();
        m_manualOverride8.clear();
        m_hasManualEdits = false;
        m_redTintImage = QImage();
        m_fgPremulImage = QImage();
    }
    emit parametersChanged();
    emit promptsChanged();
    emit overlayUpdated();
}

void AiMattingTool::clearSession()
{
    const bool hadAnything = hasPrompts() || m_hasPreview || m_hasManualEdits;
    m_prompts = {};
    m_promptDragging = false;
    m_promptIsBoxDrag = false;
    m_liveDragBoxCanvas = QRect();
    m_brushDragging = false;
    m_hasPreview = false;
    m_previewRoiCanvas = QRect();
    m_previewWorkingSize = QSize();
    m_previewRgb8.clear();
    m_previewAlpha8.clear();
    m_manualOverride8.clear();
    m_hasManualEdits = false;
    m_redTintImage = QImage();
    m_fgPremulImage = QImage();
    if (m_comparingOriginal) {
        setComparingOriginal(false);
    }
    if (m_interactionMode != AiMattingInteractionMode::Prompt) {
        m_interactionMode = AiMattingInteractionMode::Prompt;
    }
    if (hadAnything) {
        emit parametersChanged();
        emit promptsChanged();
        emit overlayUpdated();
    }
}

void AiMattingTool::setBoxPrompt(const QRect& boxCanvas)
{
    if (!boxCanvas.isValid() || boxCanvas.isEmpty()) {
        return;
    }
    m_prompts.boxCanvas = boxCanvas;
    m_prompts.points.clear();
    m_hasManualEdits = false;
    if (!m_manualOverride8.empty()) {
        std::fill(m_manualOverride8.begin(), m_manualOverride8.end(), static_cast<std::uint8_t>(128));
    }
    emit parametersChanged();
    emit promptsChanged();
    emit overlayUpdated();
}

void AiMattingTool::addPointPrompt(const QPointF& canvasPos, bool positive)
{
    m_prompts.points.push_back(algo::MattingPointPrompt{canvasPos, positive});
    emit parametersChanged();
    emit promptsChanged();
    emit overlayUpdated();
}

QRect AiMattingTool::computeAdaptiveFocusRoi(
    const algo::MattingPromptSet& prompts,
    const QSize& canvasSize,
    const QRect& existingRoiCanvas)
{
    const QRect canvasRect(QPoint(0, 0), canvasSize);
    if (!canvasRect.isValid() || canvasRect.isEmpty()) {
        return {};
    }

    // 中小尺寸画幅（<= 2400px）：直接整图一次性编码，后续全图任意点/框均 <30ms 即时响应
    constexpr int kWholeCanvasMaxEdge = 2400;
    if (std::max(canvasSize.width(), canvasSize.height()) <= kWholeCanvasMaxEdge) {
        return canvasRect;
    }

    if (prompts.isEmpty()) {
        return canvasRect;
    }

    QRect promptBounds;
    if (prompts.boxCanvas.isValid() && !prompts.boxCanvas.isEmpty()) {
        promptBounds = prompts.boxCanvas.intersected(canvasRect);
    }
    for (const auto& pt : prompts.points) {
        const QPoint ip(
            std::clamp(static_cast<int>(std::lround(pt.canvasPos.x())), 0, canvasSize.width() - 1),
            std::clamp(static_cast<int>(std::lround(pt.canvasPos.y())), 0, canvasSize.height() - 1));
        const QRect ptRect(ip.x() - 4, ip.y() - 4, 9, 9);
        promptBounds = promptBounds.isEmpty() ? ptRect : promptBounds.united(ptRect);
    }
    promptBounds = promptBounds.intersected(canvasRect);
    if (promptBounds.isEmpty()) {
        return canvasRect;
    }

    // 若已存在有效编码 ROI，且所有提示仍舒适位于该 ROI 内（且 ROI 尺寸与目标比例合理），直接复用免重编码
    if (existingRoiCanvas.isValid() && !existingRoiCanvas.isEmpty()) {
        const QRect clampedExisting = existingRoiCanvas.intersected(canvasRect);
        const bool containsAll = clampedExisting.contains(promptBounds);
        const bool boxTooTinyForExisting = prompts.boxCanvas.isValid() && !prompts.boxCanvas.isEmpty()
            && std::max(clampedExisting.width(), clampedExisting.height())
                > std::max(1600, std::max(prompts.boxCanvas.width(), prompts.boxCanvas.height()) * 5);
        if (containsAll && !boxTooTinyForExisting) {
            return clampedExisting;
        }
    }

    // 大图/1GB 长卷：围绕提示区外扩 55% 上下文，最小边长 960px，保证局部编码既有背景参考又保持高特征分辨率
    const int baseSpan = std::max(promptBounds.width(), promptBounds.height());
    const int padX = std::max(160, static_cast<int>(std::lround(promptBounds.width() * 0.55)));
    const int padY = std::max(160, static_cast<int>(std::lround(promptBounds.height() * 0.55)));
    QRect roi = promptBounds.adjusted(-padX, -padY, padX, padY);

    constexpr int kMinLargeRoiSpan = 960;
    if (roi.width() < kMinLargeRoiSpan && baseSpan < kMinLargeRoiSpan) {
        const int extra = (kMinLargeRoiSpan - roi.width() + 1) / 2;
        roi.adjust(-extra, 0, extra, 0);
    }
    if (roi.height() < kMinLargeRoiSpan && baseSpan < kMinLargeRoiSpan) {
        const int extra = (kMinLargeRoiSpan - roi.height() + 1) / 2;
        roi.adjust(0, -extra, 0, extra);
    }

    roi = roi.intersected(canvasRect);
    return roi.isEmpty() ? canvasRect : roi;
}

void AiMattingTool::onPointerPress(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers mods)
{
    if (m_busy || !ctx.document || !ctx.document->hasVisibleContent()) {
        return;
    }

    const QSize canvasSize = ctx.document->canvasSize();
    const QPointF clamped = clampPointToCanvas(canvasPos, canvasSize);
    m_hasHover = true;
    m_hoverCanvasPos = clamped;

    if (m_interactionMode == AiMattingInteractionMode::KeepBrush
        || m_interactionMode == AiMattingInteractionMode::EraseBrush) {
        if (btn != Qt::LeftButton || !m_hasPreview) {
            return;
        }
        m_brushDragging = true;
        m_lastBrushCanvas = clamped;
        m_brushDistRem = 0.0;
        const bool keep = (m_interactionMode == AiMattingInteractionMode::KeepBrush);
        applyManualBrushDab(clamped, keep);
        rebuildPreviewImages();
        emit overlayUpdated();
        return;
    }

    // 智能点选 / 框选模式：支持左键拉框、左键正点(+)、右键/Alt+左键负点(-)
    if (btn != Qt::LeftButton && btn != Qt::RightButton) {
        return;
    }
    m_promptDragging = true;
    m_promptIsBoxDrag = false;
    m_promptPressBtn = btn;
    m_promptPressMods = mods;
    m_promptPressCanvas = clamped;
    m_promptPressScreen = ctx.viewportTransform ? ctx.viewportTransform->canvasToScreen(clamped) : clamped;
    m_liveDragBoxCanvas = QRect();
    emit overlayUpdated();
}

void AiMattingTool::onPointerMove(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButtons btns,
    Qt::KeyboardModifiers /*mods*/)
{
    if (!ctx.document) {
        return;
    }
    const QSize canvasSize = ctx.document->canvasSize();
    const QPointF clamped = clampPointToCanvas(canvasPos, canvasSize);
    m_hasHover = true;
    m_hoverCanvasPos = clamped;

    if (m_busy) {
        return;
    }

    if (m_brushDragging && (btns & Qt::LeftButton) && m_hasPreview) {
        const bool keep = (m_interactionMode == AiMattingInteractionMode::KeepBrush);
        applyManualBrushLine(m_lastBrushCanvas, clamped, keep);
        m_lastBrushCanvas = clamped;
        rebuildPreviewImages();
        emit overlayUpdated();
        return;
    }

    if (m_promptDragging && m_promptPressBtn == Qt::LeftButton && (btns & Qt::LeftButton)
        && !(m_promptPressMods & Qt::AltModifier)) {
        const QPointF curScreen = ctx.viewportTransform ? ctx.viewportTransform->canvasToScreen(clamped) : clamped;
        const double screenDist = std::hypot(curScreen.x() - m_promptPressScreen.x(), curScreen.y() - m_promptPressScreen.y());
        if (screenDist >= kBoxDragThresholdScreenPx) {
            m_promptIsBoxDrag = true;
            m_liveDragBoxCanvas = makeNormalizedCanvasRect(m_promptPressCanvas, clamped, canvasSize);
        }
        emit overlayUpdated();
        return;
    }

    if (m_interactionMode == AiMattingInteractionMode::KeepBrush
        || m_interactionMode == AiMattingInteractionMode::EraseBrush) {
        emit overlayUpdated();
    }
}

void AiMattingTool::onPointerRelease(
    const ToolContext& ctx,
    const QPointF& canvasPos,
    Qt::MouseButton btn,
    Qt::KeyboardModifiers /*mods*/)
{
    if (!ctx.document) {
        return;
    }
    const QSize canvasSize = ctx.document->canvasSize();
    const QPointF clamped = clampPointToCanvas(canvasPos, canvasSize);
    m_hasHover = true;
    m_hoverCanvasPos = clamped;

    if (m_brushDragging && btn == Qt::LeftButton) {
        m_brushDragging = false;
        emit parametersChanged();
        emit manualBrushEdited();
        emit overlayUpdated();
        return;
    }

    if (!m_promptDragging || btn != m_promptPressBtn) {
        return;
    }

    const bool wasBox = m_promptIsBoxDrag;
    const QRect box = m_liveDragBoxCanvas;
    const Qt::KeyboardModifiers pressMods = m_promptPressMods;
    m_promptDragging = false;
    m_promptIsBoxDrag = false;
    m_liveDragBoxCanvas = QRect();

    if (wasBox && box.width() >= 4 && box.height() >= 4) {
        // 新拉框：开启新的目标框选（清空旧点与手动涂抹，避免跨对象干扰）
        setBoxPrompt(box);
    } else {
        const bool isNegative = (btn == Qt::RightButton) || (pressMods & Qt::AltModifier);
        addPointPrompt(clamped, !isNegative);
    }
}

bool AiMattingTool::onKeyPress(const ToolContext& /*ctx*/, QKeyEvent* event)
{
    if (!event) {
        return false;
    }
    const int key = event->key();
    if (key == Qt::Key_Backslash) {
        if (!event->isAutoRepeat() && hasPreviewMatte()) {
            setComparingOriginal(true);
        }
        return true;
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        if (!m_busy && hasPreviewMatte()) {
            emit applyRequested();
        }
        return true;
    }
    if (key == Qt::Key_Escape) {
        if (m_busy) {
            emit cancelRequested();
        } else if (hasPrompts() || hasPreviewMatte()) {
            clearSession();
        }
        return true;
    }
    if (key == Qt::Key_Backspace || key == Qt::Key_Delete) {
        if (!m_busy && hasPrompts()) {
            undoLastPrompt();
        }
        return true;
    }
    if (key == Qt::Key_BracketLeft) {
        setBrushDiameter(std::max(4, m_brushDiameter - (m_brushDiameter > 40 ? 8 : 4)));
        return true;
    }
    if (key == Qt::Key_BracketRight) {
        setBrushDiameter(std::min(300, m_brushDiameter + (m_brushDiameter >= 40 ? 8 : 4)));
        return true;
    }
    return false;
}

bool AiMattingTool::onKeyRelease(const ToolContext& /*ctx*/, QKeyEvent* event)
{
    if (!event) {
        return false;
    }
    if (event->key() == Qt::Key_Backslash && !event->isAutoRepeat()) {
        if (m_comparingOriginal) {
            setComparingOriginal(false);
        }
        return true;
    }
    return false;
}

void AiMattingTool::ensureBrushMaskCache()
{
    if (!m_brushMaskDirty && m_brushMaskCache.size == m_brushDiameter) {
        return;
    }
    m_brushMaskCache = algo::buildRadialBrushMask(m_brushDiameter, 0.55f);
    m_brushMaskDirty = false;
}

void AiMattingTool::ensureManualOverrideAllocated()
{
    if (!m_hasPreview) {
        return;
    }
    const std::size_t n = static_cast<std::size_t>(m_previewWorkingSize.width()) * m_previewWorkingSize.height();
    if (m_manualOverride8.size() != n) {
        m_manualOverride8.assign(n, static_cast<std::uint8_t>(128));
    }
}

void AiMattingTool::applyManualBrushDab(const QPointF& canvasPos, bool keepMode)
{
    if (!m_hasPreview || m_previewRoiCanvas.isEmpty() || m_previewWorkingSize.isEmpty()) {
        return;
    }
    ensureManualOverrideAllocated();

    const int ww = m_previewWorkingSize.width();
    const int wh = m_previewWorkingSize.height();
    const double sx = static_cast<double>(ww) / static_cast<double>(m_previewRoiCanvas.width());
    const double sy = static_cast<double>(wh) / static_cast<double>(m_previewRoiCanvas.height());

    const double cx = (canvasPos.x() - static_cast<double>(m_previewRoiCanvas.left())) * sx;
    const double cy = (canvasPos.y() - static_cast<double>(m_previewRoiCanvas.top())) * sy;
    const double workRadius = std::max(1.5, (static_cast<double>(m_brushDiameter) * 0.5) * std::max(sx, sy));

    const int x0 = std::max(0, static_cast<int>(std::floor(cx - workRadius)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - workRadius)));
    const int x1 = std::min(ww - 1, static_cast<int>(std::ceil(cx + workRadius)));
    const int y1 = std::min(wh - 1, static_cast<int>(std::ceil(cy + workRadius)));
    if (x0 > x1 || y0 > y1) {
        return;
    }

    const double hardR = workRadius * 0.55;
    const double softSpan = std::max(1.0, workRadius - hardR);
    for (int y = y0; y <= y1; ++y) {
        const double dy = (static_cast<double>(y) + 0.5) - cy;
        const std::size_t rowOff = static_cast<std::size_t>(y) * ww;
        for (int x = x0; x <= x1; ++x) {
            const double dx = (static_cast<double>(x) + 0.5) - cx;
            const double dist = std::hypot(dx, dy);
            if (dist > workRadius) {
                continue;
            }
            float strength = 1.0f;
            if (dist > hardR) {
                const float t = static_cast<float>(std::clamp((dist - hardR) / softSpan, 0.0, 1.0));
                strength = 1.0f - t * t * (3.0f - 2.0f * t);
            }
            if (strength <= 1e-3f) {
                continue;
            }
            const std::size_t idx = rowOff + static_cast<std::size_t>(x);
            const float curOv = static_cast<float>(m_manualOverride8[idx]);
            const float targetOv = keepMode ? 255.0f : 0.0f;
            const float nextOv = curOv * (1.0f - strength) + targetOv * strength;
            m_manualOverride8[idx] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(nextOv)), 0, 255));

            // 同步即时更新预览 Alpha，保证 60 FPS 跟手手感
            const float curA = static_cast<float>(m_previewAlpha8[idx]);
            const float nextA = keepMode
                ? (curA * (1.0f - strength) + 255.0f * strength)
                : (curA * (1.0f - strength));
            m_previewAlpha8[idx] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(nextA)), 0, 255));
            m_hasManualEdits = true;
        }
    }
}

void AiMattingTool::applyManualBrushLine(const QPointF& fromCanvas, const QPointF& toCanvas, bool keepMode)
{
    const double dx = toCanvas.x() - fromCanvas.x();
    const double dy = toCanvas.y() - fromCanvas.y();
    const double dist = std::hypot(dx, dy);
    const double step = std::max(1.5, static_cast<double>(m_brushDiameter) * 0.22);
    if (dist < 1e-4) {
        return;
    }

    double traveled = step - m_brushDistRem;
    while (traveled <= dist) {
        const double t = traveled / dist;
        applyManualBrushDab(QPointF(fromCanvas.x() + dx * t, fromCanvas.y() + dy * t), keepMode);
        traveled += step;
    }
    m_brushDistRem = dist - (traveled - step);
}

void AiMattingTool::rebuildPreviewImages()
{
    if (!m_hasPreview || m_previewWorkingSize.isEmpty()) {
        m_redTintImage = QImage();
        m_fgPremulImage = QImage();
        return;
    }

    const int w = m_previewWorkingSize.width();
    const int h = m_previewWorkingSize.height();
    const std::size_t n = static_cast<std::size_t>(w) * h;
    if (m_previewAlpha8.size() != n || m_previewRgb8.size() != n * 3U) {
        return;
    }

    if (m_previewMode == algo::MattingPreviewMode::RedOverlay) {
        if (m_redTintImage.size() != m_previewWorkingSize || m_redTintImage.format() != QImage::Format_RGBA8888) {
            m_redTintImage = QImage(w, h, QImage::Format_RGBA8888);
        }
        for (int y = 0; y < h; ++y) {
            const std::uint8_t* aRow = m_previewAlpha8.data() + static_cast<std::size_t>(y) * w;
            const std::uint8_t* aPrev = (y > 0) ? (aRow - w) : aRow;
            const std::uint8_t* aNext = (y + 1 < h) ? (aRow + w) : aRow;
            std::uint8_t* dst = m_redTintImage.scanLine(y);
            for (int x = 0; x < w; ++x) {
                const std::uint8_t a = aRow[x];
                const bool inside = (a >= 128);
                bool isContour = false;
                if (inside) {
                    const int xl = (x > 0) ? (x - 1) : x;
                    const int xr = (x + 1 < w) ? (x + 1) : x;
                    if (aRow[xl] < 128 || aRow[xr] < 128 || aPrev[x] < 128 || aNext[x] < 128) {
                        isContour = true;
                    }
                }
                if (isContour) {
                    // 清晰青白高亮轮廓线，便于精确检视发丝/衣纹贴边
                    dst[x * 4 + 0] = 95;
                    dst[x * 4 + 1] = 235;
                    dst[x * 4 + 2] = 255;
                    dst[x * 4 + 3] = 225;
                } else {
                    const std::uint8_t bgWeight = static_cast<std::uint8_t>(255 - a);
                    const std::uint8_t overlayA = static_cast<std::uint8_t>((static_cast<int>(bgWeight) * 136) / 255);
                    dst[x * 4 + 0] = 220;
                    dst[x * 4 + 1] = 44;
                    dst[x * 4 + 2] = 68;
                    dst[x * 4 + 3] = overlayA;
                }
            }
        }
    } else {
        if (m_fgPremulImage.size() != m_previewWorkingSize
            || m_fgPremulImage.format() != QImage::Format_RGBA8888_Premultiplied) {
            m_fgPremulImage = QImage(w, h, QImage::Format_RGBA8888_Premultiplied);
        }
        for (int y = 0; y < h; ++y) {
            const std::uint8_t* rgbRow = m_previewRgb8.data() + static_cast<std::size_t>(y) * w * 3U;
            const std::uint8_t* aRow = m_previewAlpha8.data() + static_cast<std::size_t>(y) * w;
            std::uint8_t* dst = m_fgPremulImage.scanLine(y);
            for (int x = 0; x < w; ++x) {
                const std::uint8_t a = aRow[x];
                if (a == 0) {
                    dst[x * 4 + 0] = 0;
                    dst[x * 4 + 1] = 0;
                    dst[x * 4 + 2] = 0;
                    dst[x * 4 + 3] = 0;
                } else if (a == 255) {
                    dst[x * 4 + 0] = rgbRow[x * 3 + 0];
                    dst[x * 4 + 1] = rgbRow[x * 3 + 1];
                    dst[x * 4 + 2] = rgbRow[x * 3 + 2];
                    dst[x * 4 + 3] = 255;
                } else {
                    dst[x * 4 + 0] = static_cast<std::uint8_t>((static_cast<int>(rgbRow[x * 3 + 0]) * a + 127) / 255);
                    dst[x * 4 + 1] = static_cast<std::uint8_t>((static_cast<int>(rgbRow[x * 3 + 1]) * a + 127) / 255);
                    dst[x * 4 + 2] = static_cast<std::uint8_t>((static_cast<int>(rgbRow[x * 3 + 2]) * a + 127) / 255);
                    dst[x * 4 + 3] = a;
                }
            }
        }
        if (m_refineParams.decontaminateEdges) {
            algo::matting::decontaminatePremulForeground(
                m_fgPremulImage.bits(),
                w,
                h,
                m_fgPremulImage.bytesPerLine(),
                4);
        }
    }
}

void AiMattingTool::paintOverlay(QPainter& painter, const ToolContext& ctx) const
{
    if (!ctx.document || !ctx.viewportTransform) {
        return;
    }

    const QRectF canvasScreenRect = ctx.viewportTransform->canvasRectInScreen();
    if (!canvasScreenRect.isValid() || canvasScreenRect.isEmpty()) {
        return;
    }

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    // 1. 抠图预览蒙版层（按住 \ 对比原图时完全隐藏）
    if (m_hasPreview && !m_comparingOriginal) {
        painter.save();
        painter.setClipRect(canvasScreenRect);

        const QPointF roiTL = ctx.viewportTransform->canvasToScreen(QPointF(m_previewRoiCanvas.left(), m_previewRoiCanvas.top()));
        const QPointF roiBR = ctx.viewportTransform->canvasToScreen(QPointF(m_previewRoiCanvas.right() + 1, m_previewRoiCanvas.bottom() + 1));
        const QRectF roiScreenRect(roiTL, roiBR);

        if (m_previewMode == algo::MattingPreviewMode::RedOverlay) {
            // ROI 外部区域铺统一红膜，内部按精确 Alpha 绘制红膜 + 轮廓高亮
            const QColor outsideTint(220, 44, 68, 136);
            if (roiScreenRect.top() > canvasScreenRect.top()) {
                painter.fillRect(
                    QRectF(canvasScreenRect.left(), canvasScreenRect.top(), canvasScreenRect.width(), roiScreenRect.top() - canvasScreenRect.top()),
                    outsideTint);
            }
            if (roiScreenRect.bottom() < canvasScreenRect.bottom()) {
                painter.fillRect(
                    QRectF(canvasScreenRect.left(), roiScreenRect.bottom(), canvasScreenRect.width(), canvasScreenRect.bottom() - roiScreenRect.bottom()),
                    outsideTint);
            }
            if (roiScreenRect.left() > canvasScreenRect.left()) {
                painter.fillRect(
                    QRectF(canvasScreenRect.left(), roiScreenRect.top(), roiScreenRect.left() - canvasScreenRect.left(), roiScreenRect.height()),
                    outsideTint);
            }
            if (roiScreenRect.right() < canvasScreenRect.right()) {
                painter.fillRect(
                    QRectF(roiScreenRect.right(), roiScreenRect.top(), canvasScreenRect.right() - roiScreenRect.right(), roiScreenRect.height()),
                    outsideTint);
            }
            if (!m_redTintImage.isNull()) {
                painter.setRenderHint(QPainter::SmoothPixmapTransform, ctx.viewportTransform->zoom() < 4.0);
                painter.drawImage(roiScreenRect, m_redTintImage);
            }
        } else {
            if (m_previewMode == algo::MattingPreviewMode::Checkerboard) {
                painter.fillRect(canvasScreenRect, createCheckerboardBrush());
            } else if (m_previewMode == algo::MattingPreviewMode::WhiteBg) {
                painter.fillRect(canvasScreenRect, QColor(255, 255, 255));
            } else {
                painter.fillRect(canvasScreenRect, QColor(18, 18, 18));
            }
            if (!m_fgPremulImage.isNull()) {
                painter.setRenderHint(QPainter::SmoothPixmapTransform, ctx.viewportTransform->zoom() < 4.0);
                painter.drawImage(roiScreenRect, m_fgPremulImage);
            }
        }

        // 若为大图局部聚焦模式，用极浅虚线提示当前聚焦编码工作区范围
        const QSize canvasSize = ctx.document->canvasSize();
        if (m_previewRoiCanvas != QRect(QPoint(0, 0), canvasSize)) {
            QPen roiPen(QColor(255, 255, 255, 110), 1.0, Qt::DotLine);
            painter.setPen(roiPen);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(roiScreenRect);
        }

        painter.restore();
    }

    // 2. 提示框与正/负点标记（按住对比原图时隐藏）
    if (!m_comparingOriginal) {
        const QRect boxToDraw = m_promptIsBoxDrag ? m_liveDragBoxCanvas : m_prompts.boxCanvas;
        if (boxToDraw.isValid() && !boxToDraw.isEmpty()) {
            const QPointF tl = ctx.viewportTransform->canvasToScreen(QPointF(boxToDraw.left(), boxToDraw.top()));
            const QPointF br = ctx.viewportTransform->canvasToScreen(QPointF(boxToDraw.right() + 1, boxToDraw.bottom() + 1));
            const QRectF boxScreen(tl, br);
            if (m_promptIsBoxDrag) {
                painter.fillRect(boxScreen, QColor(64, 186, 255, 34));
            }
            painter.setPen(QPen(QColor(0, 0, 0, 175), 3.0, Qt::SolidLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(boxScreen);
            painter.setPen(QPen(QColor(72, 206, 255, 245), 1.5, Qt::DashLine));
            painter.drawRect(boxScreen);
        }

        for (const auto& pt : m_prompts.points) {
            const QPointF sp = ctx.viewportTransform->canvasToScreen(pt.canvasPos);
            constexpr double kRad = 6.5;
            const QColor fill = pt.positive ? QColor(34, 197, 94) : QColor(239, 68, 68);
            painter.setPen(QPen(QColor(0, 0, 0, 180), 2.8));
            painter.setBrush(fill);
            painter.drawEllipse(sp, kRad, kRad);
            painter.setPen(QPen(QColor(255, 255, 255), 1.5));
            painter.drawEllipse(sp, kRad, kRad);

            // 绘制 + / - 图标
            painter.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(sp.x() - 3.2, sp.y()), QPointF(sp.x() + 3.2, sp.y()));
            if (pt.positive) {
                painter.drawLine(QPointF(sp.x(), sp.y() - 3.2), QPointF(sp.x(), sp.y() + 3.2));
            }
        }
    }

    // 3. 保留/擦除画笔光标圆环
    if (m_hasHover && !m_busy
        && (m_interactionMode == AiMattingInteractionMode::KeepBrush
            || m_interactionMode == AiMattingInteractionMode::EraseBrush)) {
        const QPointF sp = ctx.viewportTransform->canvasToScreen(m_hoverCanvasPos);
        const double r = std::max(3.0, (static_cast<double>(m_brushDiameter) * 0.5) * ctx.viewportTransform->zoom());
        const QColor ringColor = (m_interactionMode == AiMattingInteractionMode::KeepBrush)
            ? QColor(52, 211, 153)
            : QColor(248, 113, 113);
        painter.setPen(QPen(QColor(0, 0, 0, 175), 2.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(sp, r, r);
        painter.setPen(QPen(ringColor, 1.3));
        painter.drawEllipse(sp, r, r);
    }

    painter.restore();
}

} // namespace yh::editor
