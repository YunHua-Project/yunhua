#include "editor_kit/canvas/CanvasViewport.h"

#include "document/Document.h"
#include "editor_kit/canvas/ICanvasSceneAdapter.h"
#include "editor_kit/canvas/RhiCanvasSurface.h"
#include "editor_kit/canvas/ViewportHudWidget.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QLabel>
#include <QMimeData>
#include <QPushButton>
#include <QResizeEvent>
#include <QUrl>
#include <QVBoxLayout>

namespace yh::editor {

CanvasViewport::CanvasViewport(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("canvasViewport"));
    setProperty("role", QStringLiteral("canvasViewportFrame"));
    setAttribute(Qt::WA_StyledBackground, true);
    setAcceptDrops(true);
    setStyleSheet(QStringLiteral(R"(
        QWidget[role="canvasViewportFrame"] {
            background-color: #242424;
            border: 1px solid #3B3B3B;
        }
        QLabel#canvasCornerBadge {
            background-color: rgba(24, 24, 24, 208);
            color: #D8D8D8;
            border: 1px solid #484848;
            border-radius: 4px;
            padding: 2px 8px;
            font-size: 11px;
            font-weight: 500;
        }
        QPushButton#canvasCloseButton {
            background-color: rgba(26, 26, 26, 212);
            color: #D0D0D0;
            border: 1px solid #4D4D4D;
            border-radius: 10px;
            font-size: 12px;
            padding: 0px;
        }
        QPushButton#canvasCloseButton:hover {
            background-color: #B84242;
            color: #FFFFFF;
            border-color: #D45B5B;
        }
    )"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);

    m_surface = new RhiCanvasSurface(this);
    layout->addWidget(m_surface);

    m_cornerBadge = new QLabel(this);
    m_cornerBadge->setObjectName(QStringLiteral("canvasCornerBadge"));
    m_cornerBadge->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_cornerBadge->setVisible(false);

    m_closeButton = new QPushButton(QStringLiteral("×"), this);
    m_closeButton->setObjectName(QStringLiteral("canvasCloseButton"));
    m_closeButton->setToolTip(QStringLiteral("关闭此参考原图画布"));
    m_closeButton->setFixedSize(20, 20);
    m_closeButton->setCursor(Qt::PointingHandCursor);
    m_closeButton->setVisible(false);
    connect(m_closeButton, &QPushButton::clicked, this, &CanvasViewport::closeRequested);

    m_hud = new ViewportHudWidget(this);
    m_hud->raise();

    connect(m_surface, &RhiCanvasSurface::viewChanged, this, [this]() {
        syncHud();
        emit viewChanged();
    });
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

void CanvasViewport::setReadOnly(bool readOnly)
{
    m_readOnly = readOnly;
    m_surface->setReadOnly(readOnly);
    setAcceptDrops(!readOnly);
    if (m_hud) {
        m_hud->setVisible(!readOnly);
    }
}

bool CanvasViewport::isReadOnly() const noexcept
{
    return m_readOnly;
}

void CanvasViewport::setClosable(bool closable)
{
    m_closable = closable;
    if (m_closeButton) {
        m_closeButton->setVisible(closable);
    }
    repositionHud();
}

void CanvasViewport::setCornerBadgeText(const QString& text)
{
    if (!m_cornerBadge) {
        return;
    }
    const QString trimmed = text.trimmed();
    m_cornerBadge->setText(trimmed);
    m_cornerBadge->setVisible(!trimmed.isEmpty());
    repositionHud();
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

void CanvasViewport::applySyncedViewTransform(double zoom, const QPointF& panOffset)
{
    m_surface->applySyncedViewTransform(zoom, panOffset);
    syncHud();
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
    constexpr int kMargin = 10;
    if (m_closeButton && m_closeButton->isVisible()) {
        m_closeButton->move(std::max(kMargin, width() - m_closeButton->width() - kMargin), 8);
        m_closeButton->raise();
    }
    if (m_cornerBadge && m_cornerBadge->isVisible()) {
        const int rightReserve = (m_closeButton && m_closeButton->isVisible())
            ? (m_closeButton->width() + kMargin * 2 + 6)
            : (kMargin * 2);
        m_cornerBadge->setMaximumWidth(std::max(44, width() - rightReserve));
        m_cornerBadge->adjustSize();
        m_cornerBadge->move(kMargin, 8);
        m_cornerBadge->raise();
    }
    if (!m_hud || !m_hud->isVisible()) {
        return;
    }
    m_hud->adjustSize();
    const int x = kMargin;
    const int y = height() - m_hud->height() - kMargin;
    m_hud->move(x, std::max(kMargin, y));
    m_hud->raise();
}

} // namespace yh::editor
