#pragma once

#include "core/PaintDevice.h"

#include <QRect>

#include <cstdint>
#include <memory>

namespace yh::doc {

// 基于 8-bit 稀疏分块的选区蒙版（套索/羽化/布尔运算/反选/AI 修复 ROI 共用）
class SelectionMask {
public:
    SelectionMask();

    bool isEmpty() const;
    QRect bounds() const noexcept { return m_bounds; }
    std::uint64_t revision() const noexcept { return m_revision; }

    void clear();
    void replaceMask(std::shared_ptr<core::PaintDevice> maskDevice, const QRect& bounds);

    std::uint8_t sampleAlpha(int x, int y) const noexcept;
    std::shared_ptr<const core::PaintDevice> alphaDevice() const noexcept { return m_mask; }

private:
    std::shared_ptr<core::PaintDevice> m_mask;
    QRect m_bounds;
    std::uint64_t m_revision = 0;
};

} // namespace yh::doc
