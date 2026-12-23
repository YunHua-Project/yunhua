#pragma once

#include <QSize>
#include <QWidget>

namespace yh::doc {
class Document;
}

namespace yh::editor {

class ICanvasSceneAdapter;
class RhiCanvasSurface;
class ToolManager;
class ViewportHudWidget;
class ViewportTransform;

// 画布视口容器：组合底层 QRhiWidget 渲染面与左下角悬浮 HUD
class CanvasViewport : public QWidget {
    Q_OBJECT

public:
    explicit CanvasViewport(QWidget* parent = nullptr);

    void setDocument(doc::Document* document);
    void setSceneAdapter(ICanvasSceneAdapter* adapter);
    void setToolManager(ToolManager* toolManager);

    ViewportTransform* viewportTransform() const;
    ViewportHudWidget* hudWidget() const noexcept { return m_hud; }
    RhiCanvasSurface* surface() const noexcept { return m_surface; }

    void fitToViewport();
    void resetToActualPixels();
    void zoomByFactor(double factor);
    void requestRedraw();
    void requestOverlayRedraw();

    void setCanvasColorSampleMode(bool enabled);
    void setCanvasPreviewOverlay(const QImage& overlayImage);

signals:
    void imageFileDropped(const QString& filePath);
    void imageFilesDropped(const QStringList& filePaths);
    void canvasColorSampled(const QPointF& canvasPos, Qt::KeyboardModifiers mods, bool isDrag);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void syncHud();
    void repositionHud();

    RhiCanvasSurface* m_surface = nullptr;
    ViewportHudWidget* m_hud = nullptr;
    doc::Document* m_document = nullptr;
    ICanvasSceneAdapter* m_sceneAdapter = nullptr;
};

} // namespace yh::editor
