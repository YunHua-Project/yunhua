#pragma once

#include "editor_kit/canvas/ViewportTransform.h"

#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRhiWidget>
#include <QTimer>

#include <cstdint>
#include <vector>

namespace yh::doc {
class Document;
}

namespace yh::editor {

class ICanvasSceneAdapter;
class ToolManager;

// Qt 6.8 原生 QRhiWidget GPU 画布渲染面（Windows 默认 Direct3D 11；消费多线程合成 Mipmap 金字塔）
class RhiCanvasSurface : public QRhiWidget {
    Q_OBJECT

public:
    explicit RhiCanvasSurface(QWidget* parent = nullptr);

    void setDocument(doc::Document* document);
    void setSceneAdapter(ICanvasSceneAdapter* adapter);
    void setToolManager(ToolManager* toolManager);
    void setReadOnly(bool readOnly);
    bool isReadOnly() const noexcept { return m_readOnly; }
    ViewportTransform* viewportTransform() noexcept { return &m_transform; }
    const ViewportTransform* viewportTransform() const noexcept { return &m_transform; }

    void setCanvasSize(const QSize& size);
    void fitToViewport();
    void resetToActualPixels();
    void zoomByFactor(double factor);
    void applySyncedViewTransform(double zoom, const QPointF& panOffset);
    void requestRedraw();
    void requestOverlayRedraw();
    void onSelectionChanged();

    // 非模态对话框（如「色彩范围」）的画布直接吸管取样与实时叠加预览通道
    void setCanvasColorSampleMode(bool enabled);
    bool isCanvasColorSampleMode() const noexcept { return m_canvasColorSampleMode; }
    void setCanvasPreviewOverlay(const QImage& overlayImage);

signals:
    void viewChanged();
    void canvasColorSampled(const QPointF& canvasPos, Qt::KeyboardModifiers mods, bool isDrag);

protected:
    void initialize(QRhiCommandBuffer* cb) override;
    void render(QRhiCommandBuffer* cb) override;
    void releaseResources() override;

    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private:
    void renderBaseSceneToImage(QImage& target) const;
    void rebuildMarchingAntsCache(const QRectF& physCanvasRect, const QSize& targetSize);
    void drawMarchingAnts(QImage& target) const;

    ViewportTransform m_transform;
    doc::Document* m_document = nullptr;
    ICanvasSceneAdapter* m_sceneAdapter = nullptr;
    ToolManager* m_toolManager = nullptr;
    QImage m_baseFrameBuffer;
    QImage m_frameBuffer;
    bool m_baseDirty = true;
    bool m_overlayDirty = true;
    bool m_autoFitOnResize = true;
    bool m_readOnly = false;
    bool m_spacePressed = false;
    bool m_panning = false;
    QPointF m_lastPanPos;

    bool m_canvasColorSampleMode = false;
    bool m_samplingCanvasColor = false;
    QImage m_canvasPreviewOverlay;

    QTimer m_antsTimer;
    int m_antsPhase = 0;
    std::uint64_t m_cachedAntsRev = 0;
    QRect m_cachedAntsCanvasRect;
    QSize m_cachedAntsTargetSize;
    std::vector<QPoint> m_antsPixels;
};

} // namespace yh::editor
