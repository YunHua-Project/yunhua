#include "book/BookPage.h"

#include <algorithm>
#include <cmath>

namespace yh::book {

BookPage::BookPage(
    QString name,
    QSize pageSize,
    std::shared_ptr<core::PaintDevice> level0Device,
    double dpi,
    QString sourceFilePath)
    : m_id(QUuid::createUuid())
    , m_name(std::move(name))
    , m_sourceFilePath(std::move(sourceFilePath))
    , m_pageSize(pageSize.isValid() ? pageSize : QSize(1, 1))
    , m_dpi(dpi > 0.0 ? dpi : 300.0)
{
    if (!level0Device) {
        level0Device = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    }
    m_displayPyramid = std::make_shared<core::TiledPyramid>(std::move(level0Device));
    m_displayPyramid->rebuildAll(m_pageSize);
    // 初始未修正时共享同一 COW 金字塔指针，零双倍内存占用
    m_originalPyramid = m_displayPyramid;
}

BookPage::BookPage(
    QUuid id,
    QString name,
    QSize pageSize,
    std::shared_ptr<core::TiledPyramid> displayPyramid,
    std::shared_ptr<core::TiledPyramid> originalPyramid,
    double dpi,
    QString sourceFilePath)
    : m_id(id.isNull() ? QUuid::createUuid() : id)
    , m_name(std::move(name))
    , m_sourceFilePath(std::move(sourceFilePath))
    , m_pageSize(pageSize.isValid() ? pageSize : QSize(1, 1))
    , m_dpi(dpi > 0.0 ? dpi : 300.0)
    , m_displayPyramid(std::move(displayPyramid))
    , m_originalPyramid(std::move(originalPyramid))
{
    if (!m_displayPyramid) {
        m_displayPyramid = std::make_shared<core::TiledPyramid>(
            std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul));
        m_displayPyramid->rebuildAll(m_pageSize);
    }
    if (!m_originalPyramid) {
        m_originalPyramid = m_displayPyramid;
    }
}

bool BookPage::hasVisualContent() const noexcept
{
    if (!m_displayPyramid) {
        return false;
    }
    auto dev = m_displayPyramid->baseDeviceForRead();
    return dev && dev->allocatedTileCount() > 0;
}

std::shared_ptr<const core::PaintDevice> BookPage::displayDeviceForRead() const noexcept
{
    return m_displayPyramid ? m_displayPyramid->baseDeviceForRead() : nullptr;
}

std::shared_ptr<const core::PaintDevice> BookPage::originalDeviceForRead() const noexcept
{
    return m_originalPyramid ? m_originalPyramid->baseDeviceForRead() : displayDeviceForRead();
}

void BookPage::setDisplayPyramid(std::shared_ptr<core::TiledPyramid> pyramid, const QSize& newSize)
{
    if (!pyramid) {
        return;
    }
    m_displayPyramid = std::move(pyramid);
    if (newSize.isValid() && !newSize.isEmpty()) {
        m_pageSize = newSize;
    }
}

void BookPage::resetDisplayToOriginal()
{
    if (!m_originalPyramid) {
        return;
    }
    m_displayPyramid = m_originalPyramid;
    m_pageSize = m_originalPyramid->baseSize();
    m_rectify = BookRectifyState{};
}

QImage BookPage::renderThumbnail(int maxEdge) const
{
    const int safeMax = std::clamp(maxEdge, 32, 1024);
    return renderThumbnail(QSize(safeMax, safeMax));
}

QImage BookPage::renderThumbnail(const QSize& maxBox) const
{
    if (!m_displayPyramid || !m_pageSize.isValid() || m_pageSize.isEmpty()) {
        return {};
    }
    const int safeW = std::clamp(maxBox.width(), 32, 1024);
    const int safeH = std::clamp(maxBox.height(), 32, 1024);
    const QSize thumbSz = m_pageSize.scaled(safeW, safeH, Qt::KeepAspectRatio);
    if (!thumbSz.isValid() || thumbSz.isEmpty()) {
        return {};
    }
    QImage img(thumbSz, QImage::Format_RGBA8888_Premultiplied);
    img.fill(Qt::transparent);
    m_displayPyramid->renderFastThumbnailRgba8(
        m_pageSize,
        thumbSz.width(),
        thumbSz.height(),
        img.bits(),
        static_cast<int>(img.bytesPerLine()));
    return img;
}

} // namespace yh::book
