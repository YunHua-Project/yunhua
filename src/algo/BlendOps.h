#pragma once

#include "algo/BlendMode.h"

#include <cstddef>
#include <cstdint>

namespace yh::algo {

// 预乘 RGBA8 单行混合核（支持不透明快路径；后续可扩展 AVX2 / SSE4.2 SIMD 分发）
void blendRgba8PremulRow(
    std::uint8_t* dst,
    const std::uint8_t* src,
    std::size_t pixelCount,
    float opacity,
    BlendMode mode);

// 2x2 盒式滤波下采样（用于多级 Mipmap 金字塔局部增量刷新）
void downsample2x2Rgba8Premul(
    const std::uint8_t* src,
    int srcWidth,
    int srcHeight,
    int srcStrideBytes,
    std::uint8_t* dst,
    int dstWidth,
    int dstHeight,
    int dstStrideBytes,
    int dirtyDstX0,
    int dirtyDstY0,
    int dirtyDstX1,
    int dirtyDstY1);

} // namespace yh::algo
