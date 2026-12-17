#include "document/SelectionMask.h"

namespace yh::doc {

SelectionMask::SelectionMask()
    : m_mask(std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8))
{
}

bool SelectionMask::isEmpty() const
{
    return !m_mask || m_mask->allocatedTileCount() == 0 || m_bounds.isEmpty();
}

void SelectionMask::clear()
{
    if (isEmpty()) {
        return;
    }
    m_mask = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
    m_bounds = QRect();
    ++m_revision;
}

void SelectionMask::replaceMask(std::shared_ptr<core::PaintDevice> maskDevice, const QRect& bounds)
{
    if (!maskDevice || maskDevice->allocatedTileCount() == 0 || bounds.isEmpty()) {
        m_mask = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
        m_bounds = QRect();
    } else {
        m_mask = std::move(maskDevice);
        m_bounds = bounds;
    }
    ++m_revision;
}

std::uint8_t SelectionMask::sampleAlpha(int x, int y) const noexcept
{
    if (isEmpty() || !m_bounds.contains(x, y)) {
        return 0;
    }
    const core::TileCoord tc = core::PaintDevice::pixelToTile(x, y);
    const auto tile = m_mask->tileForRead(tc);
    if (!tile) {
        return 0;
    }
    const int lx = x - tc.x * core::kTileSize;
    const int ly = y - tc.y * core::kTileSize;
    return tile->data()[static_cast<std::size_t>(ly) * core::kTileSize + static_cast<std::size_t>(lx)];
}

} // namespace yh::doc
