#include "algo/BlendOps.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yh::algo {

void blendRgba8PremulRow(
    std::uint8_t* dst,
    const std::uint8_t* src,
    std::size_t pixelCount,
    float opacity,
    BlendMode mode)
{
    const float clampedOpacity = std::clamp(opacity, 0.0f, 1.0f);
    if (clampedOpacity <= 0.0f || pixelCount == 0) {
        return;
    }

    const int opacity255 = static_cast<int>(std::lround(clampedOpacity * 255.0f));

    if (mode == BlendMode::Normal) {
        if (opacity255 == 255) {
            for (std::size_t i = 0; i < pixelCount; ++i) {
                const std::size_t idx = i * 4;
                const std::uint8_t sa = src[idx + 3];
                if (sa == 0) {
                    continue;
                }
                if (sa == 255 || dst[idx + 3] == 0) {
                    std::memcpy(dst + idx, src + idx, 4);
                    continue;
                }
                const std::uint32_t invSa = 255U - sa;
                dst[idx + 0] = static_cast<std::uint8_t>(std::min(255U, src[idx + 0] + ((dst[idx + 0] * invSa + 127U) / 255U)));
                dst[idx + 1] = static_cast<std::uint8_t>(std::min(255U, src[idx + 1] + ((dst[idx + 1] * invSa + 127U) / 255U)));
                dst[idx + 2] = static_cast<std::uint8_t>(std::min(255U, src[idx + 2] + ((dst[idx + 2] * invSa + 127U) / 255U)));
                dst[idx + 3] = static_cast<std::uint8_t>(std::min(255U, sa + ((dst[idx + 3] * invSa + 127U) / 255U)));
            }
            return;
        }

        for (std::size_t i = 0; i < pixelCount; ++i) {
            const std::size_t idx = i * 4;
            const std::uint32_t sa = (static_cast<std::uint32_t>(src[idx + 3]) * static_cast<std::uint32_t>(opacity255) + 127U) / 255U;
            if (sa == 0) {
                continue;
            }
            const std::uint32_t sr = (static_cast<std::uint32_t>(src[idx + 0]) * static_cast<std::uint32_t>(opacity255) + 127U) / 255U;
            const std::uint32_t sg = (static_cast<std::uint32_t>(src[idx + 1]) * static_cast<std::uint32_t>(opacity255) + 127U) / 255U;
            const std::uint32_t sb = (static_cast<std::uint32_t>(src[idx + 2]) * static_cast<std::uint32_t>(opacity255) + 127U) / 255U;
            const std::uint32_t invSa = 255U - sa;

            dst[idx + 0] = static_cast<std::uint8_t>(std::min(255U, sr + ((dst[idx + 0] * invSa + 127U) / 255U)));
            dst[idx + 1] = static_cast<std::uint8_t>(std::min(255U, sg + ((dst[idx + 1] * invSa + 127U) / 255U)));
            dst[idx + 2] = static_cast<std::uint8_t>(std::min(255U, sb + ((dst[idx + 2] * invSa + 127U) / 255U)));
            dst[idx + 3] = static_cast<std::uint8_t>(std::min(255U, sa + ((dst[idx + 3] * invSa + 127U) / 255U)));
        }
        return;
    }

    auto blendChannel = [mode](float cs, float cd) -> float {
        switch (mode) {
        case BlendMode::Multiply:
            return cs * cd;
        case BlendMode::Screen:
            return cs + cd - cs * cd;
        case BlendMode::Overlay:
            return (cd < 0.5f) ? (2.0f * cs * cd) : (1.0f - 2.0f * (1.0f - cs) * (1.0f - cd));
        case BlendMode::Darken:
            return std::min(cs, cd);
        case BlendMode::Lighten:
            return std::max(cs, cd);
        default:
            return cs;
        }
    };

    for (std::size_t i = 0; i < pixelCount; ++i) {
        const std::size_t idx = i * 4;
        const float sa = (static_cast<float>(src[idx + 3]) / 255.0f) * clampedOpacity;
        if (sa <= 1e-6f) {
            continue;
        }
        const float sr = (static_cast<float>(src[idx + 0]) / 255.0f) * clampedOpacity;
        const float sg = (static_cast<float>(src[idx + 1]) / 255.0f) * clampedOpacity;
        const float sb = (static_cast<float>(src[idx + 2]) / 255.0f) * clampedOpacity;

        const float da = static_cast<float>(dst[idx + 3]) / 255.0f;
        const float dr = static_cast<float>(dst[idx + 0]) / 255.0f;
        const float dg = static_cast<float>(dst[idx + 1]) / 255.0f;
        const float db = static_cast<float>(dst[idx + 2]) / 255.0f;

        const float invSa = 1.0f - sa;
        const float invDa = 1.0f - da;

        float outR = sr;
        float outG = sg;
        float outB = sb;
        if (da > 1e-6f) {
            const float csR = sr / sa;
            const float csG = sg / sa;
            const float csB = sb / sa;
            const float cdR = dr / da;
            const float cdG = dg / da;
            const float cdB = db / da;
            outR = sa * da * blendChannel(csR, cdR) + sr * invDa + dr * invSa;
            outG = sa * da * blendChannel(csG, cdG) + sg * invDa + dg * invSa;
            outB = sa * da * blendChannel(csB, cdB) + sb * invDa + db * invSa;
        }
        const float outA = sa + da * invSa;

        dst[idx + 0] = static_cast<std::uint8_t>(std::clamp(std::lround(outR * 255.0f), 0L, 255L));
        dst[idx + 1] = static_cast<std::uint8_t>(std::clamp(std::lround(outG * 255.0f), 0L, 255L));
        dst[idx + 2] = static_cast<std::uint8_t>(std::clamp(std::lround(outB * 255.0f), 0L, 255L));
        dst[idx + 3] = static_cast<std::uint8_t>(std::clamp(std::lround(outA * 255.0f), 0L, 255L));
    }
}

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
    int dirtyDstY1)
{
    if (!src || !dst || srcWidth <= 0 || srcHeight <= 0 || dstWidth <= 0 || dstHeight <= 0) {
        return;
    }

    const int x0 = std::clamp(dirtyDstX0, 0, dstWidth - 1);
    const int y0 = std::clamp(dirtyDstY0, 0, dstHeight - 1);
    const int x1 = std::clamp(dirtyDstX1, 0, dstWidth - 1);
    const int y1 = std::clamp(dirtyDstY1, 0, dstHeight - 1);

    for (int dy = y0; dy <= y1; ++dy) {
        const int sy0 = std::min(dy * 2, srcHeight - 1);
        const int sy1 = std::min(sy0 + 1, srcHeight - 1);
        const std::uint8_t* row0 = src + static_cast<std::ptrdiff_t>(sy0) * srcStrideBytes;
        const std::uint8_t* row1 = src + static_cast<std::ptrdiff_t>(sy1) * srcStrideBytes;
        std::uint8_t* dstRow = dst + static_cast<std::ptrdiff_t>(dy) * dstStrideBytes;

        for (int dx = x0; dx <= x1; ++dx) {
            const int sx0 = std::min(dx * 2, srcWidth - 1);
            const int sx1 = std::min(sx0 + 1, srcWidth - 1);

            const std::uint8_t* p00 = row0 + static_cast<std::ptrdiff_t>(sx0) * 4;
            const std::uint8_t* p10 = row0 + static_cast<std::ptrdiff_t>(sx1) * 4;
            const std::uint8_t* p01 = row1 + static_cast<std::ptrdiff_t>(sx0) * 4;
            const std::uint8_t* p11 = row1 + static_cast<std::ptrdiff_t>(sx1) * 4;

            std::uint8_t* out = dstRow + static_cast<std::ptrdiff_t>(dx) * 4;
            out[0] = static_cast<std::uint8_t>((p00[0] + p10[0] + p01[0] + p11[0] + 2) >> 2);
            out[1] = static_cast<std::uint8_t>((p00[1] + p10[1] + p01[1] + p11[1] + 2) >> 2);
            out[2] = static_cast<std::uint8_t>((p00[2] + p10[2] + p01[2] + p11[2] + 2) >> 2);
            out[3] = static_cast<std::uint8_t>((p00[3] + p10[3] + p01[3] + p11[3] + 2) >> 2);
        }
    }
}

} // namespace yh::algo
