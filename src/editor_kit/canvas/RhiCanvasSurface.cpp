#include "editor_kit/canvas/RhiCanvasSurface.h"

#include "document/Document.h"
#include "editor_kit/canvas/ICanvasSceneAdapter.h"
#include "editor_kit/tools/ToolManager.h"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QWheelEvent>

#include <rhi/qrhi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yh::editor {

namespace {

constexpr int kCheckerCellLogical = 10;

QBrush createDarkCheckerBrush(int cellPx)
{
    const int size = std::max(4, cellPx);
    QImage tile(size * 2, size * 2, QImage::Format_RGBA8888);
    tile.fill(QColor(0x25, 0x25, 0x25));

    QPainter p(&tile);
    p.fillRect(0, 0, size, size, QColor(0x35, 0x35, 0x35));
    p.fillRect(size, size, size, size, QColor(0x35, 0x35, 0x35));
    return QBrush(tile);
}

} // namespace

RhiCanvasSurface::RhiCanvasSurface(QWidget* parent)
    : QRhiWidget(parent)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    const QString platform = QGuiApplication::platformName();
    if (platform == QStringLiteral("offscreen") || platform == QStringLiteral("minimal")) {
        setApi(QRhiWidget::Api::Null);
    } else {
#ifdef Q_OS_WIN
        setApi(QRhiWidget::Api::Direct3D11);
#endif
    }

    // 选区动态蚂蚁线动画定时器（仅在存在非空选区时启动，零空闲开销）
    m_antsTimer.setInterval(120);
    connect(&m_antsTimer, &QTimer::timeout, this, [this]() {
        if (!m_document || m_document->selection()->isEmpty()) {
            m_antsTimer.stop();
            return;
        }
        if (m_canvasColorSampleMode || !m_canvasPreviewOverlay.isNull()) {
            return;
        }
        if (m_toolManager && m_toolManager->activeTool() && m_toolManager->activeTool()->suppressesMarchingAnts()) {
            return;
        }
        m_antsPhase = (m_antsPhase + 1) & 7;
        requestOverlayRedraw();
    });
}

void RhiCanvasSurface::setDocument(doc::Document* document)
{
    m_sceneAdapter = nullptr;
    m_document = document;
    m_cachedAntsRev = 0;
    m_antsPixels.clear();
    if (m_document) {
        setCanvasSize(m_document->canvasSize());
        onSelectionChanged();
    } else {
        m_antsTimer.stop();
        requestRedraw();
    }
}

void RhiCanvasSurface::setSceneAdapter(ICanvasSceneAdapter* adapter)
{
    if (m_sceneAdapter == adapter) {
        return;
    }
    if (m_sceneAdapter) {
        disconnect(m_sceneAdapter, nullptr, this, nullptr);
    }
    m_document = nullptr;
    m_antsTimer.stop();
    m_antsPixels.clear();
    m_sceneAdapter = adapter;
    if (m_sceneAdapter) {
        connect(m_sceneAdapter, &ICanvasSceneAdapter::canvasSizeChanged, this, &RhiCanvasSurface::setCanvasSize);
        connect(m_sceneAdapter, &ICanvasSceneAdapter::sceneRedrawRequested, this, &RhiCanvasSurface::requestRedraw);
        connect(m_sceneAdapter, &ICanvasSceneAdapter::overlayRedrawRequested, this, &RhiCanvasSurface::requestOverlayRedraw);
        connect(m_sceneAdapter, &ICanvasSceneAdapter::cursorUpdateRequested, this, [this]() {
            if (!m_panning && !m_spacePressed && m_sceneAdapter) {
                setCursor(m_sceneAdapter->hoverCursor(m_transform.screenToCanvas(mapFromGlobal(QCursor::pos()))));
            }
        });
        const QSize sz = m_sceneAdapter->canvasSize();
        if (sz.isValid() && !sz.isEmpty()) {
            setCanvasSize(sz);
        } else {
            m_transform.setCanvasSize(QSize());
            requestRedraw();
            emit viewChanged();
        }
    } else {
        requestRedraw();
    }
}

void RhiCanvasSurface::setToolManager(ToolManager* toolManager)
{
    m_toolManager = toolManager;
    if (m_toolManager) {
        connect(m_toolManager, &ToolManager::activeToolChanged, this, [this](ToolId) {
            if (m_readOnly) {
                return;
            }
            if (ITool* tool = m_toolManager->activeTool()) {
                setCursor(tool->cursor());
            } else {
                unsetCursor();
            }
            requestOverlayRedraw();
        });
    }
}

void RhiCanvasSurface::setReadOnly(bool readOnly)
{
    if (m_readOnly == readOnly) {
        return;
    }
    m_readOnly = readOnly;
    if (m_readOnly) {
        m_autoFitOnResize = false;
        m_canvasColorSampleMode = false;
        m_samplingCanvasColor = false;
        m_canvasPreviewOverlay = QImage();
        if (!m_panning && !m_spacePressed) {
            unsetCursor();
        }
    }
    requestOverlayRedraw();
}

void RhiCanvasSurface::setCanvasSize(const QSize& size)
{
    m_transform.setCanvasSize(size);
    if (!m_readOnly) {
        m_autoFitOnResize = true;
        if (width() > 20 && height() > 20) {
            m_transform.fitToViewport(24.0);
        }
    }
    requestRedraw();
    if (!m_readOnly) {
        emit viewChanged();
    }
}

void RhiCanvasSurface::fitToViewport()
{
    m_autoFitOnResize = !m_readOnly;
    if (width() > 20 && height() > 20) {
        m_transform.fitToViewport(24.0);
    }
    requestRedraw();
    emit viewChanged();
}

void RhiCanvasSurface::resetToActualPixels()
{
    m_autoFitOnResize = false;
    m_transform.resetToActualPixels();
    requestRedraw();
    emit viewChanged();
}

void RhiCanvasSurface::zoomByFactor(double factor)
{
    m_autoFitOnResize = false;
    m_transform.zoomAroundScreenPoint(factor, QPointF(width() * 0.5, height() * 0.5));
    requestRedraw();
    emit viewChanged();
}

void RhiCanvasSurface::applySyncedViewTransform(double zoom, const QPointF& panOffset)
{
    m_autoFitOnResize = false;
    m_transform.setZoom(zoom);
    m_transform.setPanOffset(panOffset);
    requestRedraw();
}

void RhiCanvasSurface::requestRedraw()
{
    m_baseDirty = true;
    m_overlayDirty = true;
    update();
}

void RhiCanvasSurface::requestOverlayRedraw()
{
    m_overlayDirty = true;
    update();
}

void RhiCanvasSurface::onSelectionChanged()
{
    m_cachedAntsRev = 0;
    if (m_document && !m_document->selection()->isEmpty()) {
        if (!m_antsTimer.isActive()) {
            m_antsTimer.start();
        }
    } else {
        m_antsTimer.stop();
        m_antsPixels.clear();
    }
    requestOverlayRedraw();
}

void RhiCanvasSurface::setCanvasColorSampleMode(bool enabled)
{
    if (m_canvasColorSampleMode == enabled) {
        return;
    }
    m_canvasColorSampleMode = enabled;
    m_samplingCanvasColor = false;
    if (enabled) {
        if (!m_panning && !m_spacePressed) {
            setCursor(Qt::CrossCursor);
        }
    } else {
        m_canvasPreviewOverlay = QImage();
        if (!m_panning && !m_spacePressed) {
            if (m_toolManager && m_toolManager->activeTool()) {
                setCursor(m_toolManager->activeTool()->cursor());
            } else {
                unsetCursor();
            }
        }
    }
    requestOverlayRedraw();
}

void RhiCanvasSurface::setCanvasPreviewOverlay(const QImage& overlayImage)
{
    m_canvasPreviewOverlay = overlayImage;
    requestOverlayRedraw();
}

void RhiCanvasSurface::initialize(QRhiCommandBuffer* /*cb*/)
{
    m_baseDirty = true;
    m_overlayDirty = true;
}

void RhiCanvasSurface::render(QRhiCommandBuffer* cb)
{
    QRhi* r = rhi();
    QRhiTexture* targetTex = colorTexture();
    if (!r || !targetTex || !cb || r->backend() == QRhi::Null) {
        return;
    }

    const QSize pixelSize = targetTex->pixelSize();
    if (!pixelSize.isValid() || pixelSize.isEmpty()) {
        return;
    }

    const bool resized = (m_baseFrameBuffer.size() != pixelSize);
    if (resized || m_baseDirty) {
        if (resized) {
            m_baseFrameBuffer = QImage(pixelSize, QImage::Format_RGBA8888);
            m_frameBuffer = QImage(pixelSize, QImage::Format_RGBA8888);
        }
        renderBaseSceneToImage(m_baseFrameBuffer);
        m_baseDirty = false;
        m_overlayDirty = true;
    }

    if (m_overlayDirty) {
        if (m_frameBuffer.size() != pixelSize) {
            m_frameBuffer = QImage(pixelSize, QImage::Format_RGBA8888);
        }
        std::memcpy(m_frameBuffer.bits(), m_baseFrameBuffer.constBits(), static_cast<std::size_t>(m_baseFrameBuffer.sizeInBytes()));

        const qreal dpr = (width() > 0) ? (static_cast<qreal>(pixelSize.width()) / static_cast<qreal>(width())) : 1.0;
        const QRectF logicalCanvasRect = m_transform.canvasRectInScreen();
        const QRectF physCanvasRect(
            logicalCanvasRect.left() * dpr,
            logicalCanvasRect.top() * dpr,
            logicalCanvasRect.width() * dpr,
            logicalCanvasRect.height() * dpr);

        if (!m_readOnly) {
            if (!m_canvasPreviewOverlay.isNull()) {
                QPainter ov(&m_frameBuffer);
                ov.setClipRect(physCanvasRect);
                ov.setRenderHint(QPainter::SmoothPixmapTransform, true);
                ov.drawImage(physCanvasRect, m_canvasPreviewOverlay);
            }

            const bool suppressAnts = m_canvasColorSampleMode
                || !m_canvasPreviewOverlay.isNull()
                || (m_toolManager && m_toolManager->activeTool()
                    && m_toolManager->activeTool()->suppressesMarchingAnts());
            if (!suppressAnts && m_document && !m_document->selection()->isEmpty()) {
                rebuildMarchingAntsCache(physCanvasRect, pixelSize);
                drawMarchingAnts(m_frameBuffer);
            }

            if (!m_canvasColorSampleMode && m_toolManager) {
                if (ITool* tool = m_toolManager->activeTool()) {
                    QPainter overlayPainter(&m_frameBuffer);
                    overlayPainter.scale(dpr, dpr);
                    tool->paintOverlay(overlayPainter, m_toolManager->context());
                }
            } else if (m_sceneAdapter) {
                QPainter overlayPainter(&m_frameBuffer);
                overlayPainter.scale(dpr, dpr);
                m_sceneAdapter->paintOverlay(overlayPainter, m_transform);
            }
        }
        m_overlayDirty = false;
    }

    QRhiResourceUpdateBatch* updates = r->nextResourceUpdateBatch();
    updates->uploadTexture(targetTex, m_frameBuffer);
    cb->resourceUpdate(updates);
}

void RhiCanvasSurface::releaseResources()
{
    m_baseFrameBuffer = QImage();
    m_frameBuffer = QImage();
    m_antsPixels.clear();
    m_baseDirty = true;
    m_overlayDirty = true;
}

void RhiCanvasSurface::resizeEvent(QResizeEvent* event)
{
    QRhiWidget::resizeEvent(event);
    m_transform.setViewportSize(event->size());
    if (!m_readOnly && m_autoFitOnResize && event->size().width() > 20 && event->size().height() > 20) {
        m_transform.fitToViewport(24.0);
    }
    requestRedraw();
    if (!m_readOnly) {
        emit viewChanged();
    }
}

void RhiCanvasSurface::wheelEvent(QWheelEvent* event)
{
    const QPoint angleDelta = event->angleDelta();
    if (angleDelta.isNull()) {
        event->ignore();
        return;
    }

    const Qt::KeyboardModifiers mods = event->modifiers();
    const double stepsY = static_cast<double>(angleDelta.y()) / 120.0;
    const double stepsX = static_cast<double>(angleDelta.x()) / 120.0;

    m_autoFitOnResize = false;

    // 与 Photoshop 默认鼠标滚轮逻辑保持完全一致：
    // - Alt + 滚轮：以鼠标光标为中心缩放画布
    // - Ctrl + 滚轮：水平滚动画布
    // - Shift + 滚轮：加速滚动画布 (3x)
    // - 普通滚轮：上下滚动画布（并原生支持触摸板/滚轮横向滚动）
    if (mods & Qt::AltModifier) {
        const double dominant = (std::fabs(stepsY) >= std::fabs(stepsX)) ? stepsY : stepsX;
        if (std::fabs(dominant) > 1e-4) {
            const double factor = std::pow(1.12, dominant);
            m_transform.zoomAroundScreenPoint(factor, event->position());
        }
    } else {
        const double scrollStepPx = (mods & Qt::ShiftModifier) ? 240.0 : 80.0;
        if (mods & Qt::ControlModifier) {
            const double dominant = (std::fabs(stepsY) >= std::fabs(stepsX)) ? stepsY : stepsX;
            m_transform.panBy(QPointF(dominant * scrollStepPx, 0.0));
        } else {
            m_transform.panBy(QPointF(stepsX * scrollStepPx, stepsY * scrollStepPx));
        }
    }

    requestRedraw();
    emit viewChanged();
    event->accept();
}

void RhiCanvasSurface::mousePressEvent(QMouseEvent* event)
{
    setFocus(Qt::MouseFocusReason);
    if (event->button() == Qt::MiddleButton || (m_spacePressed && event->button() == Qt::LeftButton)) {
        m_panning = true;
        m_lastPanPos = event->position();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }

    if (m_readOnly) {
        event->ignore();
        return;
    }

    if (m_canvasColorSampleMode) {
        if (event->button() == Qt::LeftButton) {
            m_samplingCanvasColor = true;
            const QPointF canvasPos = m_transform.screenToCanvas(event->position());
            emit canvasColorSampled(canvasPos, event->modifiers(), false);
            event->accept();
            return;
        }
        QRhiWidget::mousePressEvent(event);
        return;
    }

    if (m_toolManager) {
        if (ITool* tool = m_toolManager->activeTool()) {
            const QPointF canvasPos = m_transform.screenToCanvas(event->position());
            tool->onPointerPress(m_toolManager->context(), canvasPos, event->button(), event->modifiers());
            requestOverlayRedraw();
        }
    } else if (m_sceneAdapter) {
        const QPointF canvasPos = m_transform.screenToCanvas(event->position());
        m_sceneAdapter->onPointerPress(canvasPos, event->button(), event->modifiers());
        requestOverlayRedraw();
    }
    QRhiWidget::mousePressEvent(event);
}

void RhiCanvasSurface::mouseMoveEvent(QMouseEvent* event)
{
    if (m_panning) {
        m_autoFitOnResize = false;
        const QPointF delta = event->position() - m_lastPanPos;
        m_lastPanPos = event->position();
        m_transform.panBy(delta);
        requestRedraw();
        emit viewChanged();
        event->accept();
        return;
    }

    if (m_readOnly) {
        event->ignore();
        return;
    }

    if (m_canvasColorSampleMode) {
        if (!m_spacePressed) {
            setCursor(Qt::CrossCursor);
        }
        if (m_samplingCanvasColor && (event->buttons() & Qt::LeftButton)) {
            const QPointF canvasPos = m_transform.screenToCanvas(event->position());
            emit canvasColorSampled(canvasPos, event->modifiers(), true);
            event->accept();
            return;
        }
        QRhiWidget::mouseMoveEvent(event);
        return;
    }

    if (m_toolManager) {
        if (ITool* tool = m_toolManager->activeTool()) {
            const QPointF canvasPos = m_transform.screenToCanvas(event->position());
            if (!m_spacePressed) {
                setCursor(tool->hoverCursor(m_toolManager->context(), canvasPos));
            }
            tool->onPointerMove(m_toolManager->context(), canvasPos, event->buttons(), event->modifiers());
            if (event->buttons() != Qt::NoButton) {
                requestOverlayRedraw();
            }
        }
    } else if (m_sceneAdapter) {
        const QPointF canvasPos = m_transform.screenToCanvas(event->position());
        if (!m_spacePressed) {
            setCursor(m_sceneAdapter->hoverCursor(canvasPos));
        }
        m_sceneAdapter->onPointerMove(canvasPos, event->buttons(), event->modifiers());
        if (event->buttons() != Qt::NoButton) {
            requestOverlayRedraw();
        }
    }
    QRhiWidget::mouseMoveEvent(event);
}

void RhiCanvasSurface::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (m_readOnly) {
        event->ignore();
        return;
    }
    if (m_canvasColorSampleMode) {
        event->accept();
        return;
    }
    if (m_toolManager) {
        if (ITool* tool = m_toolManager->activeTool()) {
            const QPointF canvasPos = m_transform.screenToCanvas(event->position());
            tool->onDoubleClick(m_toolManager->context(), canvasPos, event->button());
            requestOverlayRedraw();
            event->accept();
            return;
        }
    } else if (m_sceneAdapter) {
        const QPointF canvasPos = m_transform.screenToCanvas(event->position());
        m_sceneAdapter->onDoubleClick(canvasPos, event->button());
        requestOverlayRedraw();
        event->accept();
        return;
    }
    QRhiWidget::mouseDoubleClickEvent(event);
}

void RhiCanvasSurface::mouseReleaseEvent(QMouseEvent* event)
{
    if (m_panning && (event->button() == Qt::MiddleButton || event->button() == Qt::LeftButton)) {
        m_panning = false;
        if (m_spacePressed) {
            setCursor(Qt::OpenHandCursor);
        } else if (m_readOnly) {
            unsetCursor();
        } else if (m_canvasColorSampleMode) {
            setCursor(Qt::CrossCursor);
        } else if (m_toolManager && m_toolManager->activeTool()) {
            setCursor(m_toolManager->activeTool()->cursor());
        } else {
            unsetCursor();
        }
        event->accept();
        return;
    }

    if (m_readOnly) {
        event->ignore();
        return;
    }

    if (m_canvasColorSampleMode) {
        if (event->button() == Qt::LeftButton) {
            m_samplingCanvasColor = false;
            event->accept();
            return;
        }
        QRhiWidget::mouseReleaseEvent(event);
        return;
    }

    if (m_toolManager) {
        if (ITool* tool = m_toolManager->activeTool()) {
            const QPointF canvasPos = m_transform.screenToCanvas(event->position());
            tool->onPointerRelease(m_toolManager->context(), canvasPos, event->button(), event->modifiers());
            requestOverlayRedraw();
        }
    } else if (m_sceneAdapter) {
        const QPointF canvasPos = m_transform.screenToCanvas(event->position());
        m_sceneAdapter->onPointerRelease(canvasPos, event->button(), event->modifiers());
        requestOverlayRedraw();
    }
    QRhiWidget::mouseReleaseEvent(event);
}

void RhiCanvasSurface::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spacePressed = true;
        if (!m_panning) {
            setCursor(Qt::OpenHandCursor);
        }
        event->accept();
        return;
    }
    if (m_readOnly) {
        QRhiWidget::keyPressEvent(event);
        return;
    }
    if (event->key() == Qt::Key_Alt && !event->isAutoRepeat()) {
        requestOverlayRedraw();
    }
    if (m_toolManager) {
        if (ITool* tool = m_toolManager->activeTool()) {
            if (tool->onKeyPress(m_toolManager->context(), event)) {
                requestOverlayRedraw();
                event->accept();
                return;
            }
        }
    } else if (m_sceneAdapter && m_sceneAdapter->onKeyPress(event->key(), event->modifiers())) {
        requestOverlayRedraw();
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace)
        && m_document && !m_document->selection()->isEmpty()) {
        if (m_document->clearSelectedPixelsOnActiveLayer()) {
            event->accept();
            return;
        }
    }
    QRhiWidget::keyPressEvent(event);
}

void RhiCanvasSurface::keyReleaseEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spacePressed = false;
        if (!m_panning) {
            if (m_readOnly) {
                unsetCursor();
            } else if (m_canvasColorSampleMode) {
                setCursor(Qt::CrossCursor);
            } else if (m_toolManager && m_toolManager->activeTool()) {
                setCursor(m_toolManager->activeTool()->cursor());
            } else {
                unsetCursor();
            }
        }
        event->accept();
        return;
    }
    if (m_readOnly) {
        QRhiWidget::keyReleaseEvent(event);
        return;
    }
    if (event->key() == Qt::Key_Alt && !event->isAutoRepeat()) {
        requestOverlayRedraw();
    }
    if (m_toolManager) {
        if (ITool* tool = m_toolManager->activeTool()) {
            if (tool->onKeyRelease(m_toolManager->context(), event)) {
                requestOverlayRedraw();
                event->accept();
                return;
            }
        }
    }
    QRhiWidget::keyReleaseEvent(event);
}

void RhiCanvasSurface::renderBaseSceneToImage(QImage& target) const
{
    target.fill(QColor(0x24, 0x24, 0x24));

    const qreal dpr = (width() > 0) ? (static_cast<qreal>(target.width()) / static_cast<qreal>(width())) : 1.0;

    QPainter painter(&target);
    painter.setRenderHint(QPainter::Antialiasing, false);

    const QSize activeCanvasSize = m_sceneAdapter
        ? m_sceneAdapter->canvasSize()
        : (m_document ? m_document->canvasSize() : m_transform.canvasSize());
    if (!activeCanvasSize.isValid() || activeCanvasSize.isEmpty()) {
        if (m_sceneAdapter) {
            const QString hint = m_sceneAdapter->emptyPlaceholderText();
            if (!hint.isEmpty()) {
                QFont f = painter.font();
                f.setPointSizeF(std::max(11.0, 12.0 * dpr));
                painter.setFont(f);
                painter.setPen(QColor(0x88, 0x88, 0x88));
                painter.drawText(target.rect(), Qt::AlignCenter, hint);
            }
        }
        return;
    }

    const QRectF logicalCanvasRect = m_transform.canvasRectInScreen();
    const QRectF physCanvasRect(
        logicalCanvasRect.left() * dpr,
        logicalCanvasRect.top() * dpr,
        logicalCanvasRect.width() * dpr,
        logicalCanvasRect.height() * dpr);

    // 柔和画布外投影
    for (int i = 5; i >= 1; --i) {
        const qreal spread = static_cast<qreal>(i) * dpr;
        QColor shadowColor(0, 0, 0, 12 + (6 - i) * 7);
        painter.setPen(Qt::NoPen);
        painter.setBrush(shadowColor);
        painter.drawRect(physCanvasRect.adjusted(-spread, -spread, spread, spread));
    }

    // 固定屏幕像素大小的暗色棋盘格透明底（缩放画布时格子尺寸恒定，对标 Photoshop）
    const int checkerCellPx = std::max(6, static_cast<int>(std::lround(kCheckerCellLogical * dpr)));
    const QBrush checkerBrush = createDarkCheckerBrush(checkerCellPx);
    painter.save();
    painter.setClipRect(physCanvasRect);
    painter.setBrushOrigin(physCanvasRect.topLeft().toPoint());
    painter.fillRect(physCanvasRect, checkerBrush);

    // 按需仅合成当前屏幕可见区域对应的 Mipmap 层级（1GB 大图仅处理 1~2MP 屏幕像素，毫秒级响应）
    const bool hasContent = m_sceneAdapter
        ? m_sceneAdapter->hasVisibleContent()
        : (m_document && m_document->hasVisibleContent());
    if (hasContent) {
        const QRectF visibleDst = physCanvasRect.intersected(QRectF(0.0, 0.0, target.width(), target.height()));
        if (!visibleDst.isEmpty() && physCanvasRect.width() > 0.0 && physCanvasRect.height() > 0.0) {
            const double u0 = (visibleDst.left() - physCanvasRect.left()) / physCanvasRect.width();
            const double v0 = (visibleDst.top() - physCanvasRect.top()) / physCanvasRect.height();
            const double u1 = (visibleDst.right() - physCanvasRect.left()) / physCanvasRect.width();
            const double v1 = (visibleDst.bottom() - physCanvasRect.top()) / physCanvasRect.height();

            const int cLeft = std::clamp(static_cast<int>(std::floor(u0 * activeCanvasSize.width())), 0, activeCanvasSize.width() - 1);
            const int cTop = std::clamp(static_cast<int>(std::floor(v0 * activeCanvasSize.height())), 0, activeCanvasSize.height() - 1);
            const int cRight = std::clamp(static_cast<int>(std::ceil(u1 * activeCanvasSize.width())) - 1, cLeft, activeCanvasSize.width() - 1);
            const int cBottom = std::clamp(static_cast<int>(std::ceil(v1 * activeCanvasSize.height())) - 1, cTop, activeCanvasSize.height() - 1);

            const double displayScale = m_transform.zoom() * dpr;
            const QRect visCanvasRect(QPoint(cLeft, cTop), QPoint(cRight, cBottom));

            auto drawCompositeFrame = [&](const std::uint8_t* pixels, int w, int h, int stride,
                                          const QRect& lvlRect, const QSize& lvlFullSize) {
                if (!pixels || w <= 0 || h <= 0 || lvlFullSize.width() <= 0 || lvlFullSize.height() <= 0) {
                    return;
                }
                const QImage compImage(pixels, w, h, stride, QImage::Format_RGBA8888_Premultiplied);
                const double lu0 = static_cast<double>(lvlRect.left()) / lvlFullSize.width();
                const double lv0 = static_cast<double>(lvlRect.top()) / lvlFullSize.height();
                const double lu1 = static_cast<double>(lvlRect.right() + 1) / lvlFullSize.width();
                const double lv1 = static_cast<double>(lvlRect.bottom() + 1) / lvlFullSize.height();

                const QRectF dstRect(
                    physCanvasRect.left() + lu0 * physCanvasRect.width(),
                    physCanvasRect.top() + lv0 * physCanvasRect.height(),
                    (lu1 - lu0) * physCanvasRect.width(),
                    (lv1 - lv0) * physCanvasRect.height());

                painter.setRenderHint(QPainter::SmoothPixmapTransform, displayScale < 2.0);
                painter.drawImage(dstRect, compImage);
            };

            if (m_sceneAdapter) {
                const CanvasViewportTileFrame frame = m_sceneAdapter->compositeViewportRegion(displayScale, visCanvasRect);
                if (!frame.isEmpty()) {
                    drawCompositeFrame(
                        frame.pixels.data(),
                        frame.width(),
                        frame.height(),
                        frame.bytesPerLine(),
                        frame.levelRect,
                        frame.levelFullSize);
                }
            } else if (m_document) {
                const doc::CompositeBuffer comp = m_document->projection()->compositeViewportRegion(
                    *m_document,
                    displayScale,
                    visCanvasRect);
                if (!comp.isEmpty()) {
                    drawCompositeFrame(
                        comp.pixels.data(),
                        comp.width(),
                        comp.height(),
                        comp.bytesPerLine(),
                        comp.levelRect,
                        comp.levelFullSize);
                }
            }
        }
    }
    painter.restore();

    // 画布外框细边线
    painter.setPen(QPen(QColor(0x41, 0x41, 0x41), std::max(1.0, dpr)));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(physCanvasRect.adjusted(0.5, 0.5, -0.5, -0.5));
}

void RhiCanvasSurface::rebuildMarchingAntsCache(const QRectF& physCanvasRect, const QSize& targetSize)
{
    if (!m_document || m_document->selection()->isEmpty() || physCanvasRect.width() <= 0.0 || physCanvasRect.height() <= 0.0) {
        m_antsPixels.clear();
        m_cachedAntsRev = 0;
        return;
    }

    const std::uint64_t rev = m_document->selection()->revision();
    const QRect quantizedCanvasRect = physCanvasRect.toAlignedRect();
    if (m_cachedAntsRev == rev && m_cachedAntsCanvasRect == quantizedCanvasRect && m_cachedAntsTargetSize == targetSize) {
        return;
    }

    m_cachedAntsRev = rev;
    m_cachedAntsCanvasRect = quantizedCanvasRect;
    m_cachedAntsTargetSize = targetSize;
    m_antsPixels.clear();

    const QSize canvasSize = m_document->canvasSize();
    const QRect selBounds = m_document->selection()->bounds();
    if (selBounds.isEmpty() || canvasSize.isEmpty()) {
        return;
    }

    const double sx0 = physCanvasRect.left() + (static_cast<double>(selBounds.left()) / canvasSize.width()) * physCanvasRect.width();
    const double sy0 = physCanvasRect.top() + (static_cast<double>(selBounds.top()) / canvasSize.height()) * physCanvasRect.height();
    const double sx1 = physCanvasRect.left() + (static_cast<double>(selBounds.right() + 1) / canvasSize.width()) * physCanvasRect.width();
    const double sy1 = physCanvasRect.top() + (static_cast<double>(selBounds.bottom() + 1) / canvasSize.height()) * physCanvasRect.height();

    const int minX = std::clamp(static_cast<int>(std::floor(sx0)) - 1, 0, targetSize.width() - 1);
    const int minY = std::clamp(static_cast<int>(std::floor(sy0)) - 1, 0, targetSize.height() - 1);
    const int maxX = std::clamp(static_cast<int>(std::ceil(sx1)) + 1, minX, targetSize.width() - 1);
    const int maxY = std::clamp(static_cast<int>(std::ceil(sy1)) + 1, minY, targetSize.height() - 1);

    const int gw = maxX - minX + 1;
    const int gh = maxY - minY + 1;
    if (gw <= 0 || gh <= 0) {
        return;
    }

    const auto maskDev = m_document->selection()->alphaDevice();
    if (!maskDev) {
        return;
    }

    // 仅在屏幕像素网格上对选区做 50% 等值线二值采样，1GB 大图下也仅扫描可视屏幕像素
    std::vector<std::uint8_t> insideGrid(static_cast<std::size_t>(gw) * static_cast<std::size_t>(gh), 0);
    const double invPhysW = static_cast<double>(canvasSize.width()) / physCanvasRect.width();
    const double invPhysH = static_cast<double>(canvasSize.height()) / physCanvasRect.height();

    for (int gy = 0; gy < gh; ++gy) {
        const double py = static_cast<double>(minY + gy) + 0.5;
        const int cy = static_cast<int>(std::floor((py - physCanvasRect.top()) * invPhysH));
        if (cy < selBounds.top() || cy > selBounds.bottom()) {
            continue;
        }
        const int tileY = cy / core::kTileSize;
        const int localY = cy - tileY * core::kTileSize;

        int cachedTileX = -1;
        std::shared_ptr<const core::Tile> cachedTile;
        std::uint8_t* gridRow = insideGrid.data() + static_cast<std::size_t>(gy) * gw;

        for (int gx = 0; gx < gw; ++gx) {
            const double px = static_cast<double>(minX + gx) + 0.5;
            const int cx = static_cast<int>(std::floor((px - physCanvasRect.left()) * invPhysW));
            if (cx < selBounds.left() || cx > selBounds.right()) {
                continue;
            }
            const int tileX = cx / core::kTileSize;
            if (tileX != cachedTileX) {
                cachedTileX = tileX;
                cachedTile = maskDev->tileForRead({tileX, tileY});
            }
            if (!cachedTile) {
                continue;
            }
            const int localX = cx - tileX * core::kTileSize;
            const std::uint8_t alpha = cachedTile->data()[static_cast<std::size_t>(localY) * core::kTileSize + localX];
            if (alpha >= 128) {
                gridRow[gx] = 1;
            }
        }
    }

    // 提取 4 邻域边界像素作为蚂蚁线轨迹
    m_antsPixels.reserve(static_cast<std::size_t>(gw + gh) * 4U);
    for (int gy = 0; gy < gh; ++gy) {
        const std::uint8_t* row = insideGrid.data() + static_cast<std::size_t>(gy) * gw;
        for (int gx = 0; gx < gw; ++gx) {
            if (!row[gx]) {
                continue;
            }
            const bool edge = (gx == 0 || !row[gx - 1])
                || (gx == gw - 1 || !row[gx + 1])
                || (gy == 0 || !insideGrid[static_cast<std::size_t>(gy - 1) * gw + gx])
                || (gy == gh - 1 || !insideGrid[static_cast<std::size_t>(gy + 1) * gw + gx]);
            if (edge) {
                m_antsPixels.emplace_back(minX + gx, minY + gy);
            }
        }
    }
}

void RhiCanvasSurface::drawMarchingAnts(QImage& target) const
{
    if (m_antsPixels.empty()) {
        return;
    }
    const int w = target.width();
    const int h = target.height();
    const int stride = static_cast<int>(target.bytesPerLine());
    std::uint8_t* bits = target.bits();

    for (const QPoint& pt : m_antsPixels) {
        if (pt.x() < 0 || pt.x() >= w || pt.y() < 0 || pt.y() >= h) {
            continue;
        }
        const bool isWhite = (((pt.x() + pt.y() + m_antsPhase) >> 2) & 1) == 0;
        std::uint8_t* px = bits + static_cast<std::ptrdiff_t>(pt.y()) * stride + static_cast<std::ptrdiff_t>(pt.x()) * 4;
        const std::uint8_t c = isWhite ? 250 : 20;
        px[0] = c;
        px[1] = c;
        px[2] = c;
        px[3] = 255;
    }
}

} // namespace yh::editor
