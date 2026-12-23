#include "editor_kit/canvas/CanvasViewport.h"

#include "document/Document.h"
#include "editor_kit/canvas/ICanvasSceneAdapter.h"
#include "editor_kit/canvas/RhiCanvasSurface.h"
#include "editor_kit/canvas/ViewportHudWidget.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QMimeData>
#include <QResizeEvent>
#include <QUrl>
#include <QVBoxLayout>

namespace yh::editor {

CanvasViewport::CanvasViewport(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("canvasViewport"));
    setAttribute(Qt::WA_StyledBackground, true);
    setAcceptDrops(true);
    setStyleSheet(QStringLiteral(R"(
        QWidget#canvasViewport {
            background-color: #242424;
            border: 1px solid #3B3B3B;
        }
    )"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);

    m_surface = new RhiCanvasSurface(this);
    layout->addWidget(m_surface);

    m_hud = new ViewportHudWidget(this);
    m_hud->raise();

    connect(m_surface, &RhiCanvasSurface::viewChanged, this, &CanvasViewport::syncHud);
    connect(m_surface, &RhiCanvasSurface::canvasColorSampled, this, &CanvasViewport::canvasColorSampled);
    connect(m_hud, &ViewportHudWidget::fitRequested, this, &CanvasViewport::fitToViewport);
    connect(m_hud, &ViewportHudWidget::actualPixelsRequested, this, &CanvasViewport::resetToActualPixels);

    syncHud();
}

void CanvasViewport::setDocument(doc::Document* document)
{
    if (m_sceneAdapter) {
        disconnect(m_sceneAdapter, nullptr, this, nullptr);
        m_sceneAdapter = nullptr;
    }
    if (m_document == document) {
        return;
    }
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
    }
    m_document = document;
    m_surface->setDocument(m_document);
    if (m_document) {
        connect(m_document, &doc::Document::canvasSizeChanged, this, [this](const QSize& size) {
            m_surface->setCanvasSize(size);
            syncHud();
        });
        connect(m_document, &doc::Document::dirtyRectChanged, this, [this](const QRect&) {
            m_surface->requestRedraw();
        });
        connect(m_document, &doc::Document::selectionChanged, this, [this]() {
            m_surface->onSelectionChanged();
        });
        connect(m_document, &doc::Document::activeSelectionChanged, this, [this](const QUuid&, const QUuid&) {
            m_surface->requestOverlayRedraw();
        });
    }
    syncHud();
}

void CanvasViewport::setSceneAdapter(ICanvasSceneAdapter* adapter)
{
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
        m_document = nullptr;
    }
    if (m_sceneAdapter == adapter) {
        return;
    }
    if (m_sceneAdapter) {
        disconnect(m_sceneAdapter, nullptr, this, nullptr);
    }
    m_sceneAdapter = adapter;
    m_surface->setSceneAdapter(m_sceneAdapter);
    if (m_sceneAdapter) {
        connect(m_sceneAdapter, &ICanvasSceneAdapter::canvasSizeChanged, this, [this](const QSize&) {
            syncHud();
        });
    }
    syncHud();
}

void CanvasViewport::setToolManager(ToolManager* toolManager)
{
    m_surface->setToolManager(toolManager);
}

ViewportTransform* CanvasViewport::viewportTransform() const
{
    return m_surface->viewportTransform();
}

void CanvasViewport::fitToViewport()
{
    m_surface->fitToViewport();
}

void CanvasViewport::resetToActualPixels()
{
    m_surface->resetToActualPixels();
}

void CanvasViewport::zoomByFactor(double factor)
{
    m_surface->zoomByFactor(factor);
}

void CanvasViewport::requestRedraw()
{
    m_surface->requestRedraw();
}

void CanvasViewport::requestOverlayRedraw()
{
    m_surface->requestOverlayRedraw();
}

void CanvasViewport::setCanvasColorSampleMode(bool enabled)
{
    m_surface->setCanvasColorSampleMode(enabled);
}

void CanvasViewport::setCanvasPreviewOverlay(const QImage& overlayImage)
{
    m_surface->setCanvasPreviewOverlay(overlayImage);
}

void CanvasViewport::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    repositionHud();
}

void CanvasViewport::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        for (const QUrl& url : event->mimeData()->urls()) {
            if (url.isLocalFile()) {
                const QString ext = QFileInfo(url.toLocalFile()).suffix().toLower();
                if (ext == QStringLiteral("png") || ext == QStringLiteral("jpg")
                    || ext == QStringLiteral("jpeg") || ext == QStringLiteral("bmp")
                    || ext == QStringLiteral("tif") || ext == QStringLiteral("tiff")
                    || ext == QStringLiteral("webp") || ext == QStringLiteral("yhproj")
                    || ext == QStringLiteral("yhbook")) {
                    event->acceptProposedAction();
                    return;
                }
            }
        }
    }
    event->ignore();
}

void CanvasViewport::dropEvent(QDropEvent* event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        QStringList localFiles;
        for (const QUrl& url : event->mimeData()->urls()) {
            if (url.isLocalFile()) {
                localFiles.append(url.toLocalFile());
            }
        }
        if (!localFiles.isEmpty()) {
            event->acceptProposedAction();
            emit imageFilesDropped(localFiles);
            emit imageFileDropped(localFiles.first());
            return;
        }
    }
    event->ignore();
}

void CanvasViewport::syncHud()
{
    if (!m_surface || !m_hud) {
        return;
    }
    m_hud->setZoomPercent(m_surface->viewportTransform()->zoomPercent());
    m_hud->setCanvasSize(m_surface->viewportTransform()->canvasSize());
    repositionHud();
}

void CanvasViewport::repositionHud()
{
    if (!m_hud) {
        return;
    }
    m_hud->adjustSize();
    constexpr int kMargin = 10;
    const int x = kMargin;
    const int y = height() - m_hud->height() - kMargin;
    m_hud->move(x, std::max(kMargin, y));
    m_hud->raise();
}

} // namespace yh::editor
