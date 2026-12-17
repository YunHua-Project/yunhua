#include "algo/BrushOps.h"

#include "algo/BlendOps.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yh::algo {

namespace {

constexpr float kPi = 3.14159265358979323846f;

} // namespace

RadialBrushMask buildRadialBrushMask(int diameterPx, float hardness01)
{
    const int size = std::clamp(diameterPx, 1, 1024);
    const float hardness = std::clamp(hardness01, 0.0f, 1.0f);

    RadialBrushMask mask;
    mask.size = size;
    mask.alpha.assign(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 0);

    if (size == 1) {
        mask.alpha[0] = 255;
        return mask;
    }

    const float radius = static_cast<float>(size) * 0.5f;
    const float center = radius;
    const float hardEdgeWidth = 1.0f;
    const float innerR = (hardness >= 0.999f)
        ? std::max(0.0f, radius - hardEdgeWidth)
        : (radius * hardness);
    const float span = std::max(1e-4f, radius - innerR);

    for (int y = 0; y < size; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f) - center;
        std::uint8_t* row = mask.alpha.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(size);
        for (int x = 0; x < size; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) - center;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist >= radius) {
                row[x] = 0;
            } else if (dist <= innerR) {
                row[x] = 255;
            } else {
                const float t = (dist - innerR) / span;
                float falloff = 0.0f;
                if (hardness >= 0.999f) {
                    // 100% 硬度：平滑 1px 抗锯齿圆边
                    falloff = 1.0f - t * t * (3.0f - 2.0f * t);
                } else {
                    // 柔边圆笔刷：经典余弦钟形平滑过渡（无同心环伪影）
                    falloff = 0.5f * (1.0f + std::cos(kPi * t));
                }
                row[x] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(falloff * 255.0f)), 0, 255));
            }
        }
    }

    return mask;
}

void applyCloneStampDab(
    const std::uint8_t* srcPatchRgba8Premul,
    const std::uint8_t* preStrokeRgba8Premul,
    std::uint8_t* strokePaintRgba8Premul,
    const std::uint8_t* brushMaskAlpha8,
    int brushMaskStride,
    int brushOffsetX,
    int brushOffsetY,
    const std::uint8_t* selectionMaskAlpha8,
    int width,
    int height,
    float flow01,
    float strokeOpacity01,
    BlendMode blendMode,
    std::uint8_t* dstLiveRgba8Premul)
{
    if (!srcPatchRgba8Premul || !preStrokeRgba8Premul || !strokePaintRgba8Premul
        || !brushMaskAlpha8 || !dstLiveRgba8Premul || width <= 0 || height <= 0) {
        return;
    }

    const float flow = std::clamp(flow01, 0.01f, 1.0f);
    const float strokeOp = std::clamp(strokeOpacity01, 0.01f, 1.0f);
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 4U;

    std::vector<std::uint8_t> modRow;
    if (selectionMaskAlpha8) {
        modRow.resize(rowBytes);
    }

    for (int y = 0; y < height; ++y) {
        const std::uint8_t* srcRow = srcPatchRgba8Premul + static_cast<std::ptrdiff_t>(y) * static_cast<std::ptrdiff_t>(rowBytes);
        const std::uint8_t* preRow = preStrokeRgba8Premul + static_cast<std::ptrdiff_t>(y) * static_cast<std::ptrdiff_t>(rowBytes);
        std::uint8_t* stkRow = strokePaintRgba8Premul + static_cast<std::ptrdiff_t>(y) * static_cast<std::ptrdiff_t>(rowBytes);
        std::uint8_t* dstRow = dstLiveRgba8Premul + static_cast<std::ptrdiff_t>(y) * static_cast<std::ptrdiff_t>(rowBytes);
        const std::uint8_t* bRow = brushMaskAlpha8
            + static_cast<std::ptrdiff_t>(brushOffsetY + y) * brushMaskStride
            + brushOffsetX;
        const std::uint8_t* selRow = selectionMaskAlpha8
            ? (selectionMaskAlpha8 + static_cast<std::ptrdiff_t>(y) * width)
            : nullptr;

        // 1. 将当前落笔按 笔刷径向遮罩 * 流量 累积到笔触级像素缓冲 strokePaint
        for (int x = 0; x < width; ++x) {
            const std::uint8_t ba = bRow[x];
            if (ba == 0) {
                continue;
            }
            const std::uint32_t dabW = (flow >= 0.999f)
                ? static_cast<std::uint32_t>(ba)
                : static_cast<std::uint32_t>(std::lround(static_cast<float>(ba) * flow));
            if (dabW == 0) {
                continue;
            }

            const std::uint8_t* sp = srcRow + static_cast<std::ptrdiff_t>(x) * 4;
            const std::uint32_t srcA = sp[3];
            if (srcA == 0U) {
                continue;
            }
            std::uint8_t* st = stkRow + static_cast<std::ptrdiff_t>(x) * 4;

            const std::uint32_t effA = (srcA * dabW + 127U) / 255U;
            if (effA == 0U) {
                continue;
            }
            if (effA >= 255U) {
                st[0] = sp[0];
                st[1] = sp[1];
                st[2] = sp[2];
                st[3] = 255;
            } else {
                const std::uint32_t invA = 255U - effA;
                st[0] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (sp[0] * dabW + st[0] * invA + 127U) / 255U));
                st[1] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (sp[1] * dabW + st[1] * invA + 127U) / 255U));
                st[2] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (sp[2] * dabW + st[2] * invA + 127U) / 255U));
                st[3] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, effA + (st[3] * invA + 127U) / 255U));
            }
        }

        // 2. 以笔触级不透明度与选区权重将 strokePaint 合成回 preStroke -> dstLive
        std::memcpy(dstRow, preRow, rowBytes);
        if (selRow) {
            for (int x = 0; x < width; ++x) {
                const std::uint32_t sa = selRow[x];
                const std::uint8_t* st = stkRow + static_cast<std::ptrdiff_t>(x) * 4;
                std::uint8_t* mp = modRow.data() + static_cast<std::ptrdiff_t>(x) * 4;
                if (sa == 0) {
                    mp[0] = mp[1] = mp[2] = mp[3] = 0;
                } else if (sa == 255) {
                    mp[0] = st[0];
                    mp[1] = st[1];
                    mp[2] = st[2];
                    mp[3] = st[3];
                } else {
                    mp[0] = static_cast<std::uint8_t>((st[0] * sa + 127U) / 255U);
                    mp[1] = static_cast<std::uint8_t>((st[1] * sa + 127U) / 255U);
                    mp[2] = static_cast<std::uint8_t>((st[2] * sa + 127U) / 255U);
                    mp[3] = static_cast<std::uint8_t>((st[3] * sa + 127U) / 255U);
                }
            }
            blendRgba8PremulRow(dstRow, modRow.data(), static_cast<std::size_t>(width), strokeOp, blendMode);
        } else {
            blendRgba8PremulRow(dstRow, stkRow, static_cast<std::size_t>(width), strokeOp, blendMode);
        }
    }
}

} // namespace yh::algo
