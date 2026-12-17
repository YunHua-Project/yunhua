#pragma once

#include <cstddef>

namespace yh::core {

constexpr int kTileSize = 64;
constexpr int kTilePixelCount = kTileSize * kTileSize;

enum class PixelFormat {
    Rgba8Premul,   // 4 bytes/px, 预乘 Alpha（首阶段交互画布默认格式）
    Rgba16Premul,  // 8 bytes/px, 16-bit 预乘 Alpha（高动态书画扫描扩展）
    Rgba32FPremul, // 16 bytes/px, 32-bit 浮点线性（调色/无缝融合高精度管线）
    Alpha8,        // 1 byte/px, 选区与蒙版通道
};

constexpr std::size_t bytesPerPixel(PixelFormat format) noexcept
{
    switch (format) {
    case PixelFormat::Rgba8Premul:
        return 4;
    case PixelFormat::Rgba16Premul:
        return 8;
    case PixelFormat::Rgba32FPremul:
        return 16;
    case PixelFormat::Alpha8:
        return 1;
    }
    return 4;
}

constexpr std::size_t tileByteSize(PixelFormat format) noexcept
{
    return static_cast<std::size_t>(kTilePixelCount) * bytesPerPixel(format);
}

} // namespace yh::core
