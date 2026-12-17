#include "algo/ColorRangeOps.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace yh::algo {

namespace {

constexpr int kLabLutSize = 8192;
constexpr float kLabLutScale = static_cast<float>(kLabLutSize - 1);

const std::array<float, 256>& srgbToLinearLut() noexcept
{
    static const std::array<float, 256> lut = []() {
        std::array<float, 256> table{};
        for (int i = 0; i < 256; ++i) {
            const float c = static_cast<float>(i) / 255.0f;
            table[static_cast<std::size_t>(i)] = (c <= 0.04045f)
                ? (c / 12.92f)
                : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return table;
    }();
    return lut;
}

// 32KB L1 驻留 labF 查找表，彻底消除逐像素 std::cbrt 调用（误差 < 0.006 Lab 单位）
const std::array<float, kLabLutSize + 1>& labFLut() noexcept
{
    static const std::array<float, kLabLutSize + 1> lut = []() {
        constexpr float kDelta3 = 0.008856451679035631f;
        constexpr float kFactor = 7.787037037037037f;
        constexpr float kOffset = 0.13793103448275862f;
        std::array<float, kLabLutSize + 1> table{};
        for (int i = 0; i <= kLabLutSize; ++i) {
            const float t = static_cast<float>(i) / kLabLutScale;
            table[static_cast<std::size_t>(i)] = (t > kDelta3) ? std::cbrt(t) : (kFactor * t + kOffset);
        }
        return table;
    }();
    return lut;
}

inline float lookupLabF(const float* lut, float t) noexcept
{
    if (t <= 0.0f) {
        return lut[0];
    }
    if (t >= 1.0f) {
        return lut[kLabLutSize - 1];
    }
    const float pos = t * kLabLutScale;
    const int idx = static_cast<int>(pos);
    const float frac = pos - static_cast<float>(idx);
    return lut[idx] + (lut[idx + 1] - lut[idx]) * frac;
}

// 预计算 sRGB -> ICC D50 归一化 XYZ 的行矩阵：直接合并 sRGB->Linear 与 D50 矩阵乘法，每通道 1 次查表
struct FastD50RgbRow {
    float rx[256];
    float gx[256];
    float bx[256];
    float ry[256];
    float gy[256];
    float by[256];
    float rz[256];
    float gz[256];
    float bz[256];
};

const FastD50RgbRow& fastD50Tables() noexcept
{
    static const FastD50RgbRow t = []() {
        FastD50RgbRow row{};
        const auto& lin = srgbToLinearLut();
        // ICC sRGB -> PCS D50 Bradford 适配矩阵（与 Adobe ACE / Photoshop 色彩引擎一致），已除以 D50 白点 (0.96422, 1.0, 0.82521)
        for (int i = 0; i < 256; ++i) {
            const float v = lin[static_cast<std::size_t>(i)];
            row.rx[i] = 0.4522564f * v;
            row.gx[i] = 0.3993538f * v;
            row.bx[i] = 0.1483898f * v;
            row.ry[i] = 0.2225045f * v;
            row.gy[i] = 0.7168786f * v;
            row.by[i] = 0.0606169f * v;
            row.rz[i] = 0.0168832f * v;
            row.gz[i] = 0.1176725f * v;
            row.bz[i] = 0.8654443f * v;
        }
        return row;
    }();
    return t;
}

inline CieLab fastSrgb8ToPsLab(const FastD50RgbRow& d50, const float* fLut, std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept
{
    const float xn = d50.rx[r] + d50.gx[g] + d50.bx[b];
    const float yn = d50.ry[r] + d50.gy[g] + d50.by[b];
    const float zn = d50.rz[r] + d50.gz[g] + d50.bz[b];

    const float fx = lookupLabF(fLut, xn);
    const float fy = lookupLabF(fLut, yn);
    const float fz = lookupLabF(fLut, zn);

    // Photoshop 内部 8-bit Lab 尺度：L = L* * 2.55 (0..255)，a/b ∈ [-128..127]
    return CieLab{
        (116.0f * fy - 16.0f) * 2.55f,
        500.0f * (fx - fy),
        200.0f * (fy - fz),
    };
}

inline void unpremultiplyRgba8(const std::uint8_t* px, std::uint8_t& r, std::uint8_t& g, std::uint8_t& b, std::uint8_t& a) noexcept
{
    a = px[3];
    if (a == 255) {
        r = px[0];
        g = px[1];
        b = px[2];
    } else if (a == 0) {
        r = g = b = 0;
    } else {
        const std::uint32_t inv = a;
        r = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(px[0]) * 255U + inv / 2U) / inv));
        g = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(px[1]) * 255U + inv / 2U) / inv));
        b = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(px[2]) * 255U + inv / 2U) / inv));
    }
}

} // namespace

CieLab srgb8ToLab(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept
{
    return fastSrgb8ToPsLab(fastD50Tables(), labFLut().data(), r, g, b);
}

PreparedColorRangeEvaluator::PreparedColorRangeEvaluator(
    const ColorRangeParams& params,
    const QSize& fullCanvasSize)
    : m_mode(params.mode)
    , m_localized(params.localizedClusters)
    , m_invert(params.invert)
{
    // 触发静态表线程安全初始化（C++11 魔法静态变量保证多线程安全）
    const auto& d50 = fastD50Tables();
    const float* fLut = labFLut().data();

    m_invCanvasW = (fullCanvasSize.width() > 0) ? (1.0f / static_cast<float>(fullCanvasSize.width())) : 0.0f;
    m_invCanvasH = (fullCanvasSize.height() > 0) ? (1.0f / static_cast<float>(fullCanvasSize.height())) : 0.0f;

    if (m_mode == ColorRangeSelectMode::SampledColors && !params.samples.empty()) {
        m_hasSamples = true;
        m_seeds.reserve(params.samples.size());

        m_minL = 1e9f;
        m_maxL = -1e9f;
        m_minA = 1e9f;
        m_maxA = -1e9f;
        m_minB = 1e9f;
        m_maxB = -1e9f;

        for (const auto& s : params.samples) {
            const CieLab lab = fastSrgb8ToPsLab(d50, fLut, s.color.r, s.color.g, s.color.b);
            m_minL = std::min(m_minL, lab.l);
            m_maxL = std::max(m_maxL, lab.l);
            m_minA = std::min(m_minA, lab.a);
            m_maxA = std::max(m_maxA, lab.a);
            m_minB = std::min(m_minB, lab.b);
            m_maxB = std::max(m_maxB, lab.b);
            m_seeds.push_back(SeedData{
                lab.l,
                lab.a,
                lab.b,
                static_cast<float>(s.normalizedPos.x()),
                static_cast<float>(s.normalizedPos.y()),
            });
        }
    }

    const int fuzz = std::clamp(params.fuzziness, 0, 200);
    if (fuzz == 0) {
        m_exactMatchOnly = true;
        m_radius = 0.5f;
        m_radiusSq = 0.25f;
        m_invRadius = 2.0f;
    } else {
        // 对齐 Photoshop 8-bit Lab 色彩范围曲线：
        // - 容差 F ∈ [1..200] 线性映射至 PS 8-bit Lab 半径 R = F * 1.28 (F=200 覆盖全亮度 0..256)
        // - 包围盒内 d=0 为 100% 选中，盒外从 d=0 起线性平滑衰减至 d=R 为 0%（无人工硬平台）
        m_exactMatchOnly = false;
        m_radius = static_cast<float>(fuzz) * 1.28f;
        m_radiusSq = m_radius * m_radius;
        m_invRadius = 1.0f / m_radius;
    }

    m_locOuter = std::max(0.02f, std::clamp(static_cast<float>(params.localizedRangePercent), 1.0f, 100.0f) * 0.0142f);
    m_locInner = m_locOuter * 0.45f;
    m_locOuterSq = m_locOuter * m_locOuter;
    m_invLocSpan = 1.0f / std::max(1e-5f, m_locOuter - m_locInner);

    m_tonalRamp = std::max(1.0f, static_cast<float>(std::clamp(params.fuzziness, 0, 100)) * 1.28f);
    m_invTonalRamp = 1.0f / m_tonalRamp;
    m_hiMin = static_cast<float>(std::clamp(params.highlightMin, 0, 255));
    m_shMax = static_cast<float>(std::clamp(params.shadowMax, 0, 255));
    m_midLow = static_cast<float>(std::clamp(std::min(params.midtoneLow, params.midtoneHigh), 0, 255));
    m_midHigh = static_cast<float>(std::clamp(std::max(params.midtoneLow, params.midtoneHigh), 0, 255));
}

ColorRangeBlockFlags PreparedColorRangeEvaluator::evaluateBlock(
    const std::uint8_t* srcRgba8Premul,
    int width,
    int height,
    int srcStrideBytes,
    const QPoint& regionOrigin,
    std::uint8_t* dstAlpha8,
    int dstStrideBytes) const noexcept
{
    ColorRangeBlockFlags flags{};
    if (!srcRgba8Premul || !dstAlpha8 || width <= 0 || height <= 0) {
        flags.allOpaque = false;
        return flags;
    }

    const auto& d50 = fastD50Tables();
    const float* fLut = labFLut().data();

    // 极速快路径：非本地化「取样颜色」（95%+ 实际使用场景，单循环零分支预测失效）
    if (m_mode == ColorRangeSelectMode::SampledColors && !m_localized) {
        if (!m_hasSamples) {
            const std::uint8_t fillVal = m_invert ? 255 : 0;
            for (int y = 0; y < height; ++y) {
                std::memset(dstAlpha8 + static_cast<std::ptrdiff_t>(y) * dstStrideBytes, fillVal, static_cast<std::size_t>(width));
            }
            flags.anyNonZero = (fillVal != 0);
            flags.allOpaque = (fillVal == 255);
            return flags;
        }

        const float minL = m_minL;
        const float maxL = m_maxL;
        const float minA = m_minA;
        const float maxA = m_maxA;
        const float minB = m_minB;
        const float maxB = m_maxB;
        const float rSq = m_radiusSq;
        const float invR = m_invRadius;
        const bool exactOnly = m_exactMatchOnly;
        const bool inv = m_invert;

        for (int y = 0; y < height; ++y) {
            const std::uint8_t* sRow = srcRgba8Premul + static_cast<std::ptrdiff_t>(y) * srcStrideBytes;
            std::uint8_t* dRow = dstAlpha8 + static_cast<std::ptrdiff_t>(y) * dstStrideBytes;

            for (int x = 0; x < width; ++x) {
                const std::uint8_t* sp = sRow + static_cast<std::ptrdiff_t>(x) * 4;
                const std::uint8_t a = sp[3];
                int outA = 0;

                if (a > 0) {
                    std::uint8_t r, g, b;
                    if (a == 255) {
                        r = sp[0];
                        g = sp[1];
                        b = sp[2];
                    } else {
                        const std::uint32_t ua = a;
                        r = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(sp[0]) * 255U + ua / 2U) / ua));
                        g = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(sp[1]) * 255U + ua / 2U) / ua));
                        b = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, (static_cast<std::uint32_t>(sp[2]) * 255U + ua / 2U) / ua));
                    }

                    const CieLab lab = fastSrgb8ToPsLab(d50, fLut, r, g, b);
                    const float dL = (lab.l < minL) ? (minL - lab.l) : ((lab.l > maxL) ? (lab.l - maxL) : 0.0f);
                    const float dA = (lab.a < minA) ? (minA - lab.a) : ((lab.a > maxA) ? (lab.a - maxA) : 0.0f);
                    const float dB = (lab.b < minB) ? (minB - lab.b) : ((lab.b > maxB) ? (lab.b - maxB) : 0.0f);
                    const float d2 = dL * dL + dA * dA + dB * dB;

                    if (d2 < rSq) {
                        if (exactOnly || d2 <= 1e-4f) {
                            outA = a;
                        } else {
                            const float w = 1.0f - std::sqrt(d2) * invR;
                            outA = static_cast<int>(w * static_cast<float>(a) + 0.5f);
                        }
                    }
                }

                if (inv) {
                    outA = 255 - outA;
                }
                const std::uint8_t v = static_cast<std::uint8_t>(outA);
                dRow[x] = v;
                if (v != 0) {
                    flags.anyNonZero = true;
                }
                if (v != 255) {
                    flags.allOpaque = false;
                }
            }
        }
        return flags;
    }

    // 通用路径：本地化颜色簇 / 6 个预设色相通道 / 高光 / 中间调 / 阴影
    const std::size_t seedCount = m_seeds.size();
    const SeedData* seedPtr = m_seeds.data();

    for (int y = 0; y < height; ++y) {
        const std::uint8_t* sRow = srcRgba8Premul + static_cast<std::ptrdiff_t>(y) * srcStrideBytes;
        std::uint8_t* dRow = dstAlpha8 + static_cast<std::ptrdiff_t>(y) * dstStrideBytes;
        const float ny = (static_cast<float>(regionOrigin.y() + y) + 0.5f) * m_invCanvasH;

        for (int x = 0; x < width; ++x) {
            std::uint8_t r = 0, g = 0, b = 0, a = 0;
            unpremultiplyRgba8(sRow + static_cast<std::ptrdiff_t>(x) * 4, r, g, b, a);

            float weight = 0.0f;
            if (a > 0) {
                switch (m_mode) {
                case ColorRangeSelectMode::SampledColors: {
                    if (seedCount > 0) {
                        const CieLab lab = fastSrgb8ToPsLab(d50, fLut, r, g, b);
                        const float nx = (static_cast<float>(regionOrigin.x() + x) + 0.5f) * m_invCanvasW;
                        float best = 0.0f;
                        for (std::size_t i = 0; i < seedCount; ++i) {
                            const SeedData& s = seedPtr[i];
                            const float dx = nx - s.nx;
                            const float dy = ny - s.ny;
                            const float sp2 = dx * dx + dy * dy;
                            if (sp2 >= m_locOuterSq) {
                                continue;
                            }
                            const float dL = lab.l - s.l;
                            const float dA = lab.a - s.a;
                            const float dB = lab.b - s.b;
                            const float d2 = dL * dL + dA * dA + dB * dB;
                            if (d2 >= m_radiusSq) {
                                continue;
                            }
                            const float cw = (m_exactMatchOnly || d2 <= 1e-4f) ? 1.0f : (1.0f - std::sqrt(d2) * m_invRadius);
                            const float sp = std::sqrt(sp2);
                            const float sw = (sp <= m_locInner) ? 1.0f : (1.0f - (sp - m_locInner) * m_invLocSpan);
                            const float w = cw * sw;
                            if (w > best) {
                                best = w;
                            }
                        }
                        weight = best;
                    }
                    break;
                }
                case ColorRangeSelectMode::Reds: {
                    const int m = std::max(g, b);
                    weight = (r > m) ? (static_cast<float>(r - m) / 255.0f) : 0.0f;
                    break;
                }
                case ColorRangeSelectMode::Yellows: {
                    const int m = std::min(r, g);
                    weight = (m > b) ? (static_cast<float>(m - b) / 255.0f) : 0.0f;
                    break;
                }
                case ColorRangeSelectMode::Greens: {
                    const int m = std::max(r, b);
                    weight = (g > m) ? (static_cast<float>(g - m) / 255.0f) : 0.0f;
                    break;
                }
                case ColorRangeSelectMode::Cyans: {
                    const int m = std::min(g, b);
                    weight = (m > r) ? (static_cast<float>(m - r) / 255.0f) : 0.0f;
                    break;
                }
                case ColorRangeSelectMode::Blues: {
                    const int m = std::max(r, g);
                    weight = (b > m) ? (static_cast<float>(b - m) / 255.0f) : 0.0f;
                    break;
                }
                case ColorRangeSelectMode::Magentas: {
                    const int m = std::min(r, b);
                    weight = (m > g) ? (static_cast<float>(m - g) / 255.0f) : 0.0f;
                    break;
                }
                case ColorRangeSelectMode::Highlights: {
                    const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                    if (lum >= m_hiMin) {
                        weight = 1.0f;
                    } else {
                        const float diff = m_hiMin - lum;
                        weight = (diff < m_tonalRamp) ? (1.0f - diff * m_invTonalRamp) : 0.0f;
                    }
                    break;
                }
                case ColorRangeSelectMode::Shadows: {
                    const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                    if (lum <= m_shMax) {
                        weight = 1.0f;
                    } else {
                        const float diff = lum - m_shMax;
                        weight = (diff < m_tonalRamp) ? (1.0f - diff * m_invTonalRamp) : 0.0f;
                    }
                    break;
                }
                case ColorRangeSelectMode::Midtones: {
                    const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                    if (lum < m_midLow) {
                        const float diff = m_midLow - lum;
                        weight = (diff < m_tonalRamp) ? (1.0f - diff * m_invTonalRamp) : 0.0f;
                    } else if (lum > m_midHigh) {
                        const float diff = lum - m_midHigh;
                        weight = (diff < m_tonalRamp) ? (1.0f - diff * m_invTonalRamp) : 0.0f;
                    } else {
                        weight = 1.0f;
                    }
                    break;
                }
                }
            }

            int outA = std::clamp(static_cast<int>(weight * static_cast<float>(a) + 0.5f), 0, 255);
            if (m_invert) {
                outA = 255 - outA;
            }
            const std::uint8_t v = static_cast<std::uint8_t>(outA);
            dRow[x] = v;
            if (v != 0) {
                flags.anyNonZero = true;
            }
            if (v != 255) {
                flags.allOpaque = false;
            }
        }
    }
    return flags;
}

void evaluateColorRangeBuffer(
    const std::uint8_t* srcRgba8Premul,
    int width,
    int height,
    int srcStrideBytes,
    const QSize& fullCanvasSize,
    const QPoint& regionOrigin,
    const ColorRangeParams& params,
    std::uint8_t* dstAlpha8,
    int dstStrideBytes)
{
    const PreparedColorRangeEvaluator eval(params, fullCanvasSize);
    eval.evaluateBlock(srcRgba8Premul, width, height, srcStrideBytes, regionOrigin, dstAlpha8, dstStrideBytes);
}

void renderColorRangePreviewRgba8(
    const std::uint8_t* srcRgba8Premul,
    const std::uint8_t* alpha8Mask,
    int width,
    int height,
    int srcStrideBytes,
    int maskStrideBytes,
    ColorRangePreviewMode previewMode,
    std::uint8_t* dstRgba8,
    int dstStrideBytes)
{
    if (!srcRgba8Premul || !dstRgba8 || width <= 0 || height <= 0) {
        return;
    }

    for (int y = 0; y < height; ++y) {
        const std::uint8_t* sRow = srcRgba8Premul + static_cast<std::ptrdiff_t>(y) * srcStrideBytes;
        const std::uint8_t* mRow = alpha8Mask ? (alpha8Mask + static_cast<std::ptrdiff_t>(y) * maskStrideBytes) : nullptr;
        std::uint8_t* dRow = dstRgba8 + static_cast<std::ptrdiff_t>(y) * dstStrideBytes;

        for (int x = 0; x < width; ++x) {
            const std::uint8_t* sp = sRow + static_cast<std::ptrdiff_t>(x) * 4;
            std::uint8_t* dp = dRow + static_cast<std::ptrdiff_t>(x) * 4;
            const std::uint8_t ma = mRow ? mRow[x] : 0;

            if (previewMode == ColorRangePreviewMode::SelectionMask) {
                dp[0] = ma;
                dp[1] = ma;
                dp[2] = ma;
                dp[3] = 255;
                continue;
            }

            const std::uint8_t checker = ((((x >> 3) + (y >> 3)) & 1) == 0) ? 42 : 58;
            const std::uint32_t invSrcA = 255U - sp[3];
            const std::uint8_t baseR = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, sp[0] + (checker * invSrcA + 127U) / 255U));
            const std::uint8_t baseG = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, sp[1] + (checker * invSrcA + 127U) / 255U));
            const std::uint8_t baseB = static_cast<std::uint8_t>(std::min<std::uint32_t>(255U, sp[2] + (checker * invSrcA + 127U) / 255U));

            if (previewMode == ColorRangePreviewMode::OriginalImage) {
                dp[0] = baseR;
                dp[1] = baseG;
                dp[2] = baseB;
                dp[3] = 255;
            } else if (previewMode == ColorRangePreviewMode::BlackMatte) {
                dp[0] = static_cast<std::uint8_t>((baseR * ma + 127U) / 255U);
                dp[1] = static_cast<std::uint8_t>((baseG * ma + 127U) / 255U);
                dp[2] = static_cast<std::uint8_t>((baseB * ma + 127U) / 255U);
                dp[3] = 255;
            } else if (previewMode == ColorRangePreviewMode::WhiteMatte) {
                const std::uint32_t invM = 255U - ma;
                dp[0] = static_cast<std::uint8_t>((baseR * ma + 255U * invM + 127U) / 255U);
                dp[1] = static_cast<std::uint8_t>((baseG * ma + 255U * invM + 127U) / 255U);
                dp[2] = static_cast<std::uint8_t>((baseB * ma + 255U * invM + 127U) / 255U);
                dp[3] = 255;
            } else {
                const std::uint32_t maskOverlay = ((255U - ma) * 140U + 127U) / 255U;
                const std::uint32_t invOv = 255U - maskOverlay;
                dp[0] = static_cast<std::uint8_t>((baseR * invOv + 225U * maskOverlay + 127U) / 255U);
                dp[1] = static_cast<std::uint8_t>((baseG * invOv + 35U * maskOverlay + 127U) / 255U);
                dp[2] = static_cast<std::uint8_t>((baseB * invOv + 35U * maskOverlay + 127U) / 255U);
                dp[3] = 255;
            }
        }
    }
}

} // namespace yh::algo
