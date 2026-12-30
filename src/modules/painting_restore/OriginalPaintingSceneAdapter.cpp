#include "modules/painting_restore/OriginalPaintingSceneAdapter.h"

#include "core/TiledPyramid.h"
#include "document/Document.h"

#include <algorithm>
#include <cmath>

namespace yh::mod {

namespace {

editor::CanvasViewportTileFrame compositePyramidViewportRegion(
    const core::TiledPyramid& pyramid,
    const QSize& imageSize,
    double displayScale,
    const QRect& visibleCanvasRect)
{
    editor::CanvasViewportTileFrame out;
    if (!imageSize.isValid() || imageSize.isEmpty()) {
        return out;
    }

    const QRect clipped = visibleCanvasRect.intersected(QRect(QPoint(0, 0), imageSize));
    if (clipped.isEmpty()) {
        return out;
    }

    const std::size_t mip = pyramid.levelForScale(displayScale);
    auto dev = pyramid.deviceAtLevel(mip);
    const QSize lvlSize = pyramid.sizeAtLevel(mip);
    if (!dev || !lvlSize.isValid() || lvlSize.isEmpty()) {
        return out;
    }

    const double sx = static_cast<double>(lvlSize.width()) / static_cast<double>(imageSize.width());
    const double sy = static_cast<double>(lvlSize.height()) / static_cast<double>(imageSize.height());

    const int x0 = std::clamp(static_cast<int>(std::floor(clipped.left() * sx)), 0, lvlSize.width() - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor(clipped.top() * sy)), 0, lvlSize.height() - 1);
    const int x1 = std::clamp(static_cast<int>(std::ceil((clipped.right() + 1) * sx)) - 1, x0, lvlSize.width() - 1);
    const int y1 = std::clamp(static_cast<int>(std::ceil((clipped.bottom() + 1) * sy)) - 1, y0, lvlSize.height() - 1);

    const QRect lvlRect(QPoint(x0, y0), QPoint(x1, y1));
    if (lvlRect.isEmpty()) {
        return out;
    }

    out.levelRect = lvlRect;
    out.levelFullSize = lvlSize;
    out.pixels.assign(
        static_cast<std::size_t>(lvlRect.width()) * static_cast<std::size_t>(lvlRect.height()) * 4U,
        0);
    dev->readRect(lvlRect, out.pixels.data(), out.bytesPerLine());
    return out;
}

} // namespace

OriginalPaintingSceneAdapter::OriginalPaintingSceneAdapter(QObject* parent)
    : editor::ICanvasSceneAdapter(parent)
{
}

void OriginalPaintingSceneAdapter::setDocument(doc::Document* document)
{
    if (m_document == document) {
        return;
    }
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
    }
    m_document = document;
    if (m_document) {
        connect(m_document, &doc::Document::originalImageChanged, this, [this]() {
            syncCanvasGeometry();
            emit sceneRedrawRequested();
        });
    }
    syncCanvasGeometry();
    emit sceneRedrawRequested();
}

QSize OriginalPaintingSceneAdapter::canvasSize() const
{
    if (!m_document || !m_document->hasOriginalImage()) {
        return {};
    }
    return m_document->originalImageSize();
}

bool OriginalPaintingSceneAdapter::hasVisibleContent() const
{
    return m_document && m_document->hasOriginalImage();
}

editor::CanvasViewportTileFrame OriginalPaintingSceneAdapter::compositeViewportRegion(
    double displayScale,
    const QRect& visibleCanvasRect) const
{
    if (!m_document || !m_document->hasOriginalImage()) {
        return {};
    }
    const auto pyrPtr = m_document->originalPyramid();
    if (!pyrPtr) {
        return {};
    }
    return compositePyramidViewportRegion(
        *pyrPtr,
        m_document->originalImageSize(),
        displayScale,
        visibleCanvasRect);
}

QString OriginalPaintingSceneAdapter::emptyPlaceholderText() const
{
    return QStringLiteral("原图对照\n打开图片或项目后在此显示不可编辑的原图");
}

void OriginalPaintingSceneAdapter::syncCanvasGeometry()
{
    const QSize sz = canvasSize();
    if (sz != m_lastEmittedSize) {
        m_lastEmittedSize = sz;
        emit canvasSizeChanged(sz);
    }
}

ReferenceImageSceneAdapter::ReferenceImageSceneAdapter(QObject* parent)
    : editor::ICanvasSceneAdapter(parent)
{
}

void ReferenceImageSceneAdapter::setImage(
    std::shared_ptr<const core::TiledPyramid> pyramid,
    const QSize& imageSize,
    const QString& title,
    const QString& sourceFilePath)
{
    const QSize oldSize = canvasSize();
    m_pyramid = std::move(pyramid);
    m_imageSize = imageSize;
    m_title = title;
    m_sourceFilePath = sourceFilePath;
    const QSize newSize = canvasSize();
    if (newSize != oldSize) {
        emit canvasSizeChanged(newSize);
    }
    emit sceneRedrawRequested();
}

QSize ReferenceImageSceneAdapter::canvasSize() const
{
    return hasVisibleContent() ? m_imageSize : QSize();
}

bool ReferenceImageSceneAdapter::hasVisibleContent() const
{
    return m_pyramid
        && m_imageSize.isValid()
        && !m_imageSize.isEmpty()
        && m_pyramid->baseDeviceForRead()
        && m_pyramid->baseDeviceForRead()->allocatedTileCount() > 0;
}

editor::CanvasViewportTileFrame ReferenceImageSceneAdapter::compositeViewportRegion(
    double displayScale,
    const QRect& visibleCanvasRect) const
{
    if (!hasVisibleContent()) {
        return {};
    }
    return compositePyramidViewportRegion(
        *m_pyramid,
        m_imageSize,
        displayScale,
        visibleCanvasRect);
}

QString ReferenceImageSceneAdapter::emptyPlaceholderText() const
{
    return QStringLiteral("原图对照");
}

} // namespace yh::mod
