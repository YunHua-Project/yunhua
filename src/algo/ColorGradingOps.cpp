#include "algo/ColorGradingOps.h"

#include <QUuid>

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

namespace yh::algo {

namespace {

inline float clamp01(float v) noexcept
{
    return std::clamp(v, 0.0f, 1.0f);
}

inline std::uint8_t floatToByte(float v) noexcept
{
    return static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(clamp01(v) * 255.0f)), 0, 255));
}

void rgbToHsl(float r, float g, float b, float& h, float& s, float& l) noexcept
{
    const float maxC = std::max({r, g, b});
    const float minC = std::min({r, g, b});
    const float delta = maxC - minC;
    l = 0.5f * (maxC + minC);

    if (delta <= 1e-6f) {
        h = 0.0f;
        s = 0.0f;
        return;
    }

    s = (l <= 0.5f)
        ? (delta / std::max(maxC + minC, 1e-6f))
        : (delta / std::max(2.0f - maxC - minC, 1e-6f));

    if (maxC == r) {
        h = 60.0f * std::fmod((g - b) / delta, 6.0f);
    } else if (maxC == g) {
        h = 60.0f * (((b - r) / delta) + 2.0f);
    } else {
        h = 60.0f * (((r - g) / delta) + 4.0f);
    }
    if (h < 0.0f) {
        h += 360.0f;
    }
}

void hslToRgb(float h, float s, float l, float& r, float& g, float& b) noexcept
{
    h = std::fmod(h, 360.0f);
    if (h < 0.0f) {
        h += 360.0f;
    }
    s = clamp01(s);
    l = clamp01(l);

    const float c = (1.0f - std::abs(2.0f * l - 1.0f)) * s;
    const float x = c * (1.0f - std::abs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = l - 0.5f * c;

    float rp = 0.0f;
    float gp = 0.0f;
    float bp = 0.0f;
    if (h < 60.0f) {
        rp = c;
        gp = x;
    } else if (h < 120.0f) {
        rp = x;
        gp = c;
    } else if (h < 180.0f) {
        gp = c;
        bp = x;
    } else if (h < 240.0f) {
        gp = x;
        bp = c;
    } else if (h < 300.0f) {
        rp = x;
        bp = c;
    } else {
        rp = c;
        bp = x;
    }
    r = clamp01(rp + m);
    g = clamp01(gp + m);
    b = clamp01(bp + m);
}

// Photoshop 风格「亮度/对比度」单通道求值（支持现代非裁切曲线与旧版线性模式）
float evalBrightnessContrastChannel(float v, const BrightnessContrastParams& p) noexcept
{
    if (p.isIdentity()) {
        return v;
    }

    if (p.useLegacy) {
        const float bOffset = static_cast<float>(std::clamp(p.brightness, -150, 150)) / 255.0f;
        const float out = clamp01(v + bOffset);
        const float cNorm = static_cast<float>(std::clamp(p.contrast, -50, 100)) / 100.0f;
        const float slope = (cNorm >= 0.0f)
            ? (1.0f / std::max(0.05f, 1.0f - cNorm * 0.85f))
            : (1.0f + cNorm * 0.85f);
        return clamp01((out - 0.5f) * slope + 0.5f);
    }

    float out = v;
    if (p.brightness != 0) {
        const float b = static_cast<float>(std::clamp(p.brightness, -150, 150)) / 150.0f;
        const float midCurve = b * 0.32f * 4.0f * out * (1.0f - out);
        const float linearLift = b * 0.14f;
        out = clamp01(out + midCurve + linearLift * (b > 0.0f ? (1.0f - out * 0.35f) : (0.65f + out * 0.35f)));
    }

    if (p.contrast != 0) {
        const float c = static_cast<float>(std::clamp(p.contrast, -50, 100)) / 100.0f;
        if (c > 0.0f) {
            constexpr float kPi = 3.14159265358979323846f;
            const float sCurve = 0.5f - 0.5f * std::cos(kPi * out);
            out = clamp01(out + (sCurve - out) * (c * 0.72f));
        } else {
            out = clamp01(out + (0.5f - out) * (-c * 0.65f));
        }
    }
    return out;
}

float sampleLut256(const std::array<float, 256>& lut, float v) noexcept
{
    const float scaled = clamp01(v) * 255.0f;
    const int idx0 = std::clamp(static_cast<int>(scaled), 0, 255);
    const int idx1 = std::min(idx0 + 1, 255);
    const float frac = scaled - static_cast<float>(idx0);
    return lut[static_cast<std::size_t>(idx0)] * (1.0f - frac)
        + lut[static_cast<std::size_t>(idx1)] * frac;
}

void applyHueSaturationValues(
    float& r,
    float& g,
    float& b,
    float hueDeltaDeg,
    float satDelta,
    float lightDelta) noexcept
{
    if (std::abs(hueDeltaDeg) < 1e-5f && std::abs(satDelta) < 1e-5f && std::abs(lightDelta) < 1e-5f) {
        return;
    }
    float h = 0.0f;
    float s = 0.0f;
    float l = 0.0f;
    rgbToHsl(r, g, b, h, s, l);

    h = std::fmod(h + hueDeltaDeg, 360.0f);
    if (h < 0.0f) {
        h += 360.0f;
    }

    if (satDelta < 0.0f) {
        s = clamp01(s * (1.0f + satDelta));
    } else if (satDelta > 0.0f) {
        s = clamp01(s + (1.0f - s) * satDelta * std::min(1.0f, s * 2.5f + 0.15f));
    }

    hslToRgb(h, s, l, r, g, b);

    if (lightDelta > 0.0f) {
        r = clamp01(r + (1.0f - r) * lightDelta);
        g = clamp01(g + (1.0f - g) * lightDelta);
        b = clamp01(b + (1.0f - b) * lightDelta);
    } else if (lightDelta < 0.0f) {
        const float k = 1.0f + lightDelta;
        r = clamp01(r * k);
        g = clamp01(g * k);
        b = clamp01(b * k);
    }
}

void applyHueSaturationLayer(float& r, float& g, float& b, const HueSaturationParams& p) noexcept
{
    const HueSatChannelValues& master = p.channel(HueSatChannel::Master);
    if (!master.isIdentity()) {
        applyHueSaturationValues(
            r,
            g,
            b,
            static_cast<float>(master.hue),
            static_cast<float>(master.saturation) / 100.0f,
            static_cast<float>(master.lightness) / 100.0f);
    }

    float h = 0.0f;
    float s = 0.0f;
    float l = 0.0f;
    rgbToHsl(r, g, b, h, s, l);
    if (s <= 1e-4f) {
        return;
    }
    const float satGate = std::clamp(s / 0.04f, 0.0f, 1.0f);

    float totalHue = 0.0f;
    float totalSat = 0.0f;
    float totalLight = 0.0f;
    bool anyActive = false;

    for (int i = 0; i < 6; ++i) {
        const auto chId = static_cast<HueSatChannel>(i + 1);
        const HueSatChannelValues& ch = p.channel(chId);
        if (ch.isIdentity()) {
            continue;
        }
        const HueRange range = p.effectiveRange(chId);
        const float w = evaluateHueRangeWeight(h, range) * satGate;
        if (w > 1e-5f) {
            totalHue += static_cast<float>(ch.hue) * w;
            totalSat += (static_cast<float>(ch.saturation) / 100.0f) * w;
            totalLight += (static_cast<float>(ch.lightness) / 100.0f) * w;
            anyActive = true;
        }
    }

    if (anyActive) {
        applyHueSaturationValues(
            r,
            g,
            b,
            totalHue,
            std::clamp(totalSat, -1.0f, 1.0f),
            std::clamp(totalLight, -1.0f, 1.0f));
    }
}

void applySelectiveColorLayer(float& r, float& g, float& b, const SelectiveColorParams& p) noexcept
{
    const float maxC = std::max({r, g, b});
    const float minC = std::min({r, g, b});
    const float midC = r + g + b - maxC - minC;

    std::array<float, 9> weights{};
    weights[static_cast<std::size_t>(SelectiveColorChannel::Reds)] =
        (maxC == r) ? std::max(0.0f, maxC - midC) : 0.0f;
    weights[static_cast<std::size_t>(SelectiveColorChannel::Yellows)] =
        (minC == b) ? std::max(0.0f, midC - minC) : 0.0f;
    weights[static_cast<std::size_t>(SelectiveColorChannel::Greens)] =
        (maxC == g) ? std::max(0.0f, maxC - midC) : 0.0f;
    weights[static_cast<std::size_t>(SelectiveColorChannel::Cyans)] =
        (minC == r) ? std::max(0.0f, midC - minC) : 0.0f;
    weights[static_cast<std::size_t>(SelectiveColorChannel::Blues)] =
        (maxC == b) ? std::max(0.0f, maxC - midC) : 0.0f;
    weights[static_cast<std::size_t>(SelectiveColorChannel::Magentas)] =
        (minC == g) ? std::max(0.0f, midC - minC) : 0.0f;
    weights[static_cast<std::size_t>(SelectiveColorChannel::Whites)] =
        (minC > 0.5f) ? (minC - 0.5f) * 2.0f : 0.0f;
    weights[static_cast<std::size_t>(SelectiveColorChannel::Neutrals)] =
        std::max(0.0f, 1.0f - (std::abs(maxC - 0.5f) + std::abs(minC - 0.5f)));
    weights[static_cast<std::size_t>(SelectiveColorChannel::Blacks)] =
        (maxC < 0.5f) ? (0.5f - maxC) * 2.0f : 0.0f;

    float deltaR = 0.0f;
    float deltaG = 0.0f;
    float deltaB = 0.0f;

    auto accumulateComponent = [&](float compVal, float w, float inkSlider, float blackSlider) -> float {
        const float ink = 1.0f - compVal;
        float deltaInk = 0.0f;
        if (p.absolute) {
            deltaInk = w * (inkSlider + blackSlider);
        } else {
            deltaInk = w * ink * (inkSlider + blackSlider + inkSlider * blackSlider);
        }
        deltaInk = std::clamp(deltaInk, -w, w);
        return -deltaInk;
    };

    for (std::size_t i = 0; i < 9; ++i) {
        const float w = weights[i];
        if (w <= 1e-5f) {
            continue;
        }
        const SelectiveColorChannelValues& ch = p.channels[i];
        if (ch.isIdentity()) {
            continue;
        }
        const float c = static_cast<float>(std::clamp(ch.cyan, -100, 100)) / 100.0f;
        const float m = static_cast<float>(std::clamp(ch.magenta, -100, 100)) / 100.0f;
        const float y = static_cast<float>(std::clamp(ch.yellow, -100, 100)) / 100.0f;
        const float k = static_cast<float>(std::clamp(ch.black, -100, 100)) / 100.0f;

        deltaR += accumulateComponent(r, w, c, k);
        deltaG += accumulateComponent(g, w, m, k);
        deltaB += accumulateComponent(b, w, y, k);
    }

    r = clamp01(r + deltaR);
    g = clamp01(g + deltaG);
    b = clamp01(b + deltaB);
}

struct CompiledGradingLayer {
    ColorGradingLayerType type = ColorGradingLayerType::BrightnessContrast;
    float opacity = 1.0f;
    BrightnessContrastParams bc;

    bool curvesRgbActive = false;
    bool curvesRedActive = false;
    bool curvesGreenActive = false;
    bool curvesBlueActive = false;
    std::array<float, 256> lutRgb{};
    std::array<float, 256> lutR{};
    std::array<float, 256> lutG{};
    std::array<float, 256> lutB{};

    HueSaturationParams hs;
    SelectiveColorParams sc;
};

std::vector<CompiledGradingLayer> compileGradingStack(const ColorGradingStack& stack)
{
    std::vector<CompiledGradingLayer> compiled;
    if (!stack.previewEnabled) {
        return compiled;
    }
    compiled.reserve(stack.layers.size());
    for (const ColorGradingLayer& layer : stack.layers) {
        if (!layer.enabled || layer.opacity <= 0 || layer.isIdentity()) {
            continue;
        }
        CompiledGradingLayer cl;
        cl.type = layer.type;
        cl.opacity = std::clamp(static_cast<float>(layer.opacity) / 100.0f, 0.0f, 1.0f);
        switch (layer.type) {
        case ColorGradingLayerType::BrightnessContrast:
            cl.bc = layer.brightnessContrast;
            break;
        case ColorGradingLayerType::Curves:
            cl.curvesRgbActive = !layer.curves.isChannelIdentity(CurveChannel::Rgb);
            cl.curvesRedActive = !layer.curves.isChannelIdentity(CurveChannel::Red);
            cl.curvesGreenActive = !layer.curves.isChannelIdentity(CurveChannel::Green);
            cl.curvesBlueActive = !layer.curves.isChannelIdentity(CurveChannel::Blue);
            if (cl.curvesRgbActive) {
                cl.lutRgb = evaluateCurveLut(layer.curves.points(CurveChannel::Rgb));
            }
            if (cl.curvesRedActive) {
                cl.lutR = evaluateCurveLut(layer.curves.points(CurveChannel::Red));
            }
            if (cl.curvesGreenActive) {
                cl.lutG = evaluateCurveLut(layer.curves.points(CurveChannel::Green));
            }
            if (cl.curvesBlueActive) {
                cl.lutB = evaluateCurveLut(layer.curves.points(CurveChannel::Blue));
            }
            break;
        case ColorGradingLayerType::HueSaturation:
            cl.hs = layer.hueSaturation;
            break;
        case ColorGradingLayerType::SelectiveColor:
            cl.sc = layer.selectiveColor;
            break;
        }
        compiled.push_back(std::move(cl));
    }
    return compiled;
}

void evaluateCompiledGradingStack(
    float r,
    float g,
    float b,
    const std::vector<CompiledGradingLayer>& compiled,
    float& outR,
    float& outG,
    float& outB) noexcept
{
    outR = clamp01(r);
    outG = clamp01(g);
    outB = clamp01(b);

    for (const CompiledGradingLayer& cl : compiled) {
        float nr = outR;
        float ng = outG;
        float nb = outB;

        switch (cl.type) {
        case ColorGradingLayerType::BrightnessContrast:
            nr = evalBrightnessContrastChannel(nr, cl.bc);
            ng = evalBrightnessContrastChannel(ng, cl.bc);
            nb = evalBrightnessContrastChannel(nb, cl.bc);
            break;
        case ColorGradingLayerType::Curves:
            if (cl.curvesRgbActive) {
                nr = sampleLut256(cl.lutRgb, nr);
                ng = sampleLut256(cl.lutRgb, ng);
                nb = sampleLut256(cl.lutRgb, nb);
            }
            if (cl.curvesRedActive) {
                nr = sampleLut256(cl.lutR, nr);
            }
            if (cl.curvesGreenActive) {
                ng = sampleLut256(cl.lutG, ng);
            }
            if (cl.curvesBlueActive) {
                nb = sampleLut256(cl.lutB, nb);
            }
            break;
        case ColorGradingLayerType::HueSaturation:
            applyHueSaturationLayer(nr, ng, nb, cl.hs);
            break;
        case ColorGradingLayerType::SelectiveColor:
            applySelectiveColorLayer(nr, ng, nb, cl.sc);
            break;
        }

        if (cl.opacity < 0.9999f) {
            const float op = cl.opacity;
            outR = outR * (1.0f - op) + nr * op;
            outG = outG * (1.0f - op) + ng * op;
            outB = outB * (1.0f - op) + nb * op;
        } else {
            outR = nr;
            outG = ng;
            outB = nb;
        }
    }
}

} // namespace

bool CurvesParams::isChannelIdentity(CurveChannel ch) const noexcept
{
    const auto& pts = points(ch);
    if (pts.size() != 2) {
        return false;
    }
    return pts[0].x == 0 && pts[0].y == 0 && pts[1].x == 255 && pts[1].y == 255;
}

bool CurvesParams::isIdentity() const noexcept
{
    return isChannelIdentity(CurveChannel::Rgb)
        && isChannelIdentity(CurveChannel::Red)
        && isChannelIdentity(CurveChannel::Green)
        && isChannelIdentity(CurveChannel::Blue);
}

HueRange defaultHueRangeForChannel(HueSatChannel ch) noexcept
{
    auto wrapDeg = [](int deg) noexcept -> int {
        const int r = deg % 360;
        return (r < 0) ? (r + 360) : r;
    };
    int center = 0;
    switch (ch) {
    case HueSatChannel::Master:
    case HueSatChannel::Reds:
        center = 0;
        break;
    case HueSatChannel::Yellows:
        center = 60;
        break;
    case HueSatChannel::Greens:
        center = 120;
        break;
    case HueSatChannel::Cyans:
        center = 180;
        break;
    case HueSatChannel::Blues:
        center = 240;
        break;
    case HueSatChannel::Magentas:
        center = 300;
        break;
    }
    return HueRange{
        wrapDeg(center - 45),
        wrapDeg(center - 15),
        wrapDeg(center + 15),
        wrapDeg(center + 45),
    };
}

float evaluateHueRangeWeight(float hueDeg, const HueRange& range) noexcept
{
    auto normDeg = [](float d) noexcept -> float {
        const float r = std::fmod(d, 360.0f);
        return (r < 0.0f) ? (r + 360.0f) : r;
    };
    auto cwDist = [&](float fromDeg, float toDeg) noexcept -> float {
        float d = normDeg(toDeg) - normDeg(fromDeg);
        if (d < 0.0f) {
            d += 360.0f;
        }
        return d;
    };

    const float oL = normDeg(static_cast<float>(range.outerLeft));
    const float iL = normDeg(static_cast<float>(range.innerLeft));
    const float iR = normDeg(static_cast<float>(range.innerRight));
    const float oR = normDeg(static_cast<float>(range.outerRight));

    const float leftFalloff = cwDist(oL, iL);
    const float coreWidth = cwDist(iL, iR);
    const float rightFalloff = cwDist(iR, oR);

    const float d1 = leftFalloff;
    const float d2 = d1 + coreWidth;
    const float d3 = d2 + rightFalloff;
    if (d3 <= 1e-5f) {
        return 0.0f;
    }

    const float p = cwDist(oL, hueDeg);
    if (p >= d3) {
        return 0.0f;
    }
    if (p < d1) {
        return (d1 > 1e-5f) ? clamp01(p / d1) : 1.0f;
    }
    if (p <= d2) {
        return 1.0f;
    }
    return (rightFalloff > 1e-5f) ? clamp01((d3 - p) / rightFalloff) : 0.0f;
}

bool HueSaturationParams::isIdentity() const noexcept
{
    for (const auto& ch : channels) {
        if (!ch.isIdentity()) {
            return false;
        }
    }
    return true;
}

bool SelectiveColorParams::isIdentity() const noexcept
{
    for (const auto& ch : channels) {
        if (!ch.isIdentity()) {
            return false;
        }
    }
    return true;
}

bool ColorGradingLayer::isIdentity() const noexcept
{
    switch (type) {
    case ColorGradingLayerType::BrightnessContrast:
        return brightnessContrast.isIdentity();
    case ColorGradingLayerType::Curves:
        return curves.isIdentity();
    case ColorGradingLayerType::HueSaturation:
        return hueSaturation.isIdentity();
    case ColorGradingLayerType::SelectiveColor:
        return selectiveColor.isIdentity();
    }
    return true;
}

bool ColorGradingLayer::operator==(const ColorGradingLayer& o) const noexcept
{
    return id == o.id && name == o.name && type == o.type && enabled == o.enabled
        && opacity == o.opacity && brightnessContrast == o.brightnessContrast
        && curves == o.curves && hueSaturation == o.hueSaturation
        && selectiveColor == o.selectiveColor;
}

bool ColorGradingStack::hasActiveEffect() const noexcept
{
    if (!previewEnabled) {
        return false;
    }
    for (const ColorGradingLayer& layer : layers) {
        if (layer.enabled && layer.opacity > 0 && !layer.isIdentity()) {
            return true;
        }
    }
    return false;
}

QString colorGradingLayerTypeName(ColorGradingLayerType type)
{
    switch (type) {
    case ColorGradingLayerType::BrightnessContrast:
        return QStringLiteral("亮度/对比度");
    case ColorGradingLayerType::Curves:
        return QStringLiteral("曲线");
    case ColorGradingLayerType::HueSaturation:
        return QStringLiteral("色相/饱和度");
    case ColorGradingLayerType::SelectiveColor:
        return QStringLiteral("可选颜色");
    }
    return QStringLiteral("亮度/对比度");
}

QString curveChannelName(CurveChannel ch)
{
    switch (ch) {
    case CurveChannel::Rgb:
        return QStringLiteral("RGB");
    case CurveChannel::Red:
        return QStringLiteral("红");
    case CurveChannel::Green:
        return QStringLiteral("绿");
    case CurveChannel::Blue:
        return QStringLiteral("蓝");
    }
    return QStringLiteral("RGB");
}

QString hueSatChannelName(HueSatChannel ch)
{
    switch (ch) {
    case HueSatChannel::Master:
        return QStringLiteral("全图");
    case HueSatChannel::Reds:
        return QStringLiteral("红色");
    case HueSatChannel::Yellows:
        return QStringLiteral("黄色");
    case HueSatChannel::Greens:
        return QStringLiteral("绿色");
    case HueSatChannel::Cyans:
        return QStringLiteral("青色");
    case HueSatChannel::Blues:
        return QStringLiteral("蓝色");
    case HueSatChannel::Magentas:
        return QStringLiteral("洋红");
    }
    return QStringLiteral("全图");
}

QString selectiveColorChannelName(SelectiveColorChannel ch)
{
    switch (ch) {
    case SelectiveColorChannel::Reds:
        return QStringLiteral("红色");
    case SelectiveColorChannel::Yellows:
        return QStringLiteral("黄色");
    case SelectiveColorChannel::Greens:
        return QStringLiteral("绿色");
    case SelectiveColorChannel::Cyans:
        return QStringLiteral("青色");
    case SelectiveColorChannel::Blues:
        return QStringLiteral("蓝色");
    case SelectiveColorChannel::Magentas:
        return QStringLiteral("洋红");
    case SelectiveColorChannel::Whites:
        return QStringLiteral("白色");
    case SelectiveColorChannel::Neutrals:
        return QStringLiteral("中性色");
    case SelectiveColorChannel::Blacks:
        return QStringLiteral("黑色");
    }
    return QStringLiteral("红色");
}

std::array<float, 256> evaluateCurveLut(const std::vector<CurvePoint>& controlPoints)
{
    std::array<float, 256> lut{};
    if (controlPoints.empty()) {
        for (int i = 0; i < 256; ++i) {
            lut[static_cast<std::size_t>(i)] = static_cast<float>(i) / 255.0f;
        }
        return lut;
    }

    std::vector<CurvePoint> pts;
    pts.reserve(controlPoints.size());
    for (const CurvePoint& p : controlPoints) {
        pts.push_back(CurvePoint{std::clamp(p.x, 0, 255), std::clamp(p.y, 0, 255)});
    }
    std::sort(pts.begin(), pts.end(), [](const CurvePoint& a, const CurvePoint& b) {
        return a.x < b.x;
    });

    std::vector<CurvePoint> uniq;
    uniq.reserve(pts.size());
    for (const CurvePoint& p : pts) {
        if (!uniq.empty() && uniq.back().x == p.x) {
            uniq.back().y = p.y;
        } else {
            uniq.push_back(p);
        }
    }

    const std::size_t n = uniq.size();
    if (n == 1) {
        lut.fill(static_cast<float>(uniq[0].y) / 255.0f);
        return lut;
    }

    std::vector<double> dx(n - 1);
    std::vector<double> dy(n - 1);
    std::vector<double> slope(n - 1);
    for (std::size_t i = 0; i + 1 < n; ++i) {
        dx[i] = static_cast<double>(uniq[i + 1].x - uniq[i].x);
        dy[i] = static_cast<double>(uniq[i + 1].y - uniq[i].y);
        slope[i] = dy[i] / std::max(1.0, dx[i]);
    }

    std::vector<double> tangents(n, 0.0);
    tangents[0] = slope[0];
    tangents[n - 1] = slope[n - 2];
    for (std::size_t i = 1; i + 1 < n; ++i) {
        if (slope[i - 1] * slope[i] <= 0.0) {
            tangents[i] = 0.0;
        } else {
            const double w1 = 2.0 * dx[i] + dx[i - 1];
            const double w2 = dx[i] + 2.0 * dx[i - 1];
            tangents[i] = (w1 + w2) / (w1 / slope[i - 1] + w2 / slope[i]);
        }
    }

    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (std::abs(slope[i]) <= 1e-9) {
            tangents[i] = 0.0;
            tangents[i + 1] = 0.0;
        } else {
            const double alpha = tangents[i] / slope[i];
            const double beta = tangents[i + 1] / slope[i];
            const double sq = alpha * alpha + beta * beta;
            if (sq > 9.0) {
                const double tau = 3.0 / std::sqrt(sq);
                tangents[i] = tau * alpha * slope[i];
                tangents[i + 1] = tau * beta * slope[i];
            }
        }
    }

    std::size_t seg = 0;
    for (int x = 0; x < 256; ++x) {
        if (x <= uniq.front().x) {
            lut[static_cast<std::size_t>(x)] = static_cast<float>(uniq.front().y) / 255.0f;
            continue;
        }
        if (x >= uniq.back().x) {
            lut[static_cast<std::size_t>(x)] = static_cast<float>(uniq.back().y) / 255.0f;
            continue;
        }
        while (seg + 1 < n && x > uniq[seg + 1].x) {
            ++seg;
        }
        const double h = dx[seg];
        const double t = static_cast<double>(x - uniq[seg].x) / h;
        const double t2 = t * t;
        const double t3 = t2 * t;
        const double h00 = 2.0 * t3 - 3.0 * t2 + 1.0;
        const double h10 = t3 - 2.0 * t2 + t;
        const double h01 = -2.0 * t3 + 3.0 * t2;
        const double h11 = t3 - t2;
        const double y = h00 * uniq[seg].y
            + h10 * h * tangents[seg]
            + h01 * uniq[seg + 1].y
            + h11 * h * tangents[seg + 1];
        lut[static_cast<std::size_t>(x)] = clamp01(static_cast<float>(y / 255.0));
    }

    return lut;
}

ColorGradingStack createStandardColorGradingStack()
{
    ColorGradingStack stack;
    stack.previewEnabled = true;

    auto makeLayer = [](ColorGradingLayerType type, const QString& name) {
        ColorGradingLayer l;
        l.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        l.type = type;
        l.name = name;
        l.enabled = true;
        l.opacity = 100;
        return l;
    };

    stack.layers.push_back(makeLayer(ColorGradingLayerType::Curves, QStringLiteral("曲线 1")));
    stack.layers.push_back(makeLayer(ColorGradingLayerType::BrightnessContrast, QStringLiteral("亮度/对比度 1")));
    stack.layers.push_back(makeLayer(ColorGradingLayerType::HueSaturation, QStringLiteral("色相/饱和度 1")));
    stack.layers.push_back(makeLayer(ColorGradingLayerType::SelectiveColor, QStringLiteral("可选颜色 1")));
    return stack;
}

AutoColorLut3D buildColorGradingLut3D(const ColorGradingStack& stack)
{
    AutoColorLut3D lut;
    const std::vector<CompiledGradingLayer> compiled = compileGradingStack(stack);
    if (compiled.empty()) {
        return lut;
    }

    constexpr int N = AutoColorLut3D::kGridSize;
    lut.lutRgbData.resize(AutoColorLut3D::kExpectedFloatCount);
    constexpr float kInv = 1.0f / static_cast<float>(N - 1);

    auto evalSlices = [&](int b0, int b1) {
        for (int b = b0; b < b1; ++b) {
            const float bf = static_cast<float>(b) * kInv;
            for (int g = 0; g < N; ++g) {
                const float gf = static_cast<float>(g) * kInv;
                const std::size_t rowOffset =
                    (static_cast<std::size_t>(b) * N + static_cast<std::size_t>(g)) * N * 3U;
                for (int r = 0; r < N; ++r) {
                    const float rf = static_cast<float>(r) * kInv;
                    float outR = rf;
                    float outG = gf;
                    float outB = bf;
                    evaluateCompiledGradingStack(rf, gf, bf, compiled, outR, outG, outB);
                    const std::size_t idx = rowOffset + static_cast<std::size_t>(r) * 3U;
                    lut.lutRgbData[idx + 0] = outR;
                    lut.lutRgbData[idx + 1] = outG;
                    lut.lutRgbData[idx + 2] = outB;
                }
            }
        }
    };

    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    if (hwThreads > 1) {
        const std::size_t workers = std::min<std::size_t>(hwThreads, 6);
        const int chunk = (N + static_cast<int>(workers) - 1) / static_cast<int>(workers);
        std::vector<std::thread> pool;
        pool.reserve(workers);
        for (std::size_t t = 0; t < workers; ++t) {
            const int b0 = static_cast<int>(t) * chunk;
            const int b1 = std::min(N, b0 + chunk);
            if (b0 < b1) {
                pool.emplace_back(evalSlices, b0, b1);
            }
        }
        for (auto& th : pool) {
            th.join();
        }
    } else {
        evalSlices(0, N);
    }

    return lut;
}

void applyColorGradingStackToRgb(
    float r,
    float g,
    float b,
    const ColorGradingStack& stack,
    float& outR,
    float& outG,
    float& outB)
{
    const std::vector<CompiledGradingLayer> compiled = compileGradingStack(stack);
    evaluateCompiledGradingStack(r, g, b, compiled, outR, outG, outB);
}

Rgb8 applyColorGradingStackToRgb8(Rgb8 rgb, const ColorGradingStack& stack)
{
    float outR = 0.0f;
    float outG = 0.0f;
    float outB = 0.0f;
    applyColorGradingStackToRgb(
        static_cast<float>(rgb.r) / 255.0f,
        static_cast<float>(rgb.g) / 255.0f,
        static_cast<float>(rgb.b) / 255.0f,
        stack,
        outR,
        outG,
        outB);
    return Rgb8{floatToByte(outR), floatToByte(outG), floatToByte(outB)};
}

void applyColorGradingStackToRgba8Premul(
    std::uint8_t* rgba8Premul,
    int width,
    int height,
    int strideBytes,
    const ColorGradingStack& stack)
{
    if (!rgba8Premul || width <= 0 || height <= 0 || strideBytes < width * 4) {
        return;
    }
    const std::vector<CompiledGradingLayer> compiled = compileGradingStack(stack);
    if (compiled.empty()) {
        return;
    }

    auto processRows = [&](int y0, int y1) {
        constexpr float kInv255 = 1.0f / 255.0f;
        for (int y = y0; y < y1; ++y) {
            std::uint8_t* row = rgba8Premul + static_cast<std::ptrdiff_t>(y) * strideBytes;
            for (int x = 0; x < width; ++x) {
                std::uint8_t* px = row + static_cast<std::ptrdiff_t>(x) * 4;
                const std::uint8_t a = px[3];
                if (a == 0) {
                    continue;
                }
                float rf = 0.0f;
                float gf = 0.0f;
                float bf = 0.0f;
                if (a == 255) {
                    rf = static_cast<float>(px[0]) * kInv255;
                    gf = static_cast<float>(px[1]) * kInv255;
                    bf = static_cast<float>(px[2]) * kInv255;
                } else {
                    const float invA = 1.0f / static_cast<float>(a);
                    rf = clamp01(static_cast<float>(px[0]) * invA);
                    gf = clamp01(static_cast<float>(px[1]) * invA);
                    bf = clamp01(static_cast<float>(px[2]) * invA);
                }

                float outR = rf;
                float outG = gf;
                float outB = bf;
                evaluateCompiledGradingStack(rf, gf, bf, compiled, outR, outG, outB);

                if (a == 255) {
                    px[0] = floatToByte(outR);
                    px[1] = floatToByte(outG);
                    px[2] = floatToByte(outB);
                } else {
                    const float af = static_cast<float>(a);
                    px[0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(outR * af)), 0, static_cast<int>(a)));
                    px[1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(outG * af)), 0, static_cast<int>(a)));
                    px[2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(outB * af)), 0, static_cast<int>(a)));
                }
            }
        }
    };

    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    if (pixelCount >= 65536U && height >= 32 && hwThreads > 1) {
        const std::size_t workerCount = std::min<std::size_t>(hwThreads, static_cast<std::size_t>(height / 16));
        const int chunk = (height + static_cast<int>(workerCount) - 1) / static_cast<int>(workerCount);
        std::vector<std::thread> workers;
        workers.reserve(workerCount);
        for (std::size_t w = 0; w < workerCount; ++w) {
            const int yb = static_cast<int>(w) * chunk;
            const int ye = std::min(height, yb + chunk);
            if (yb < ye) {
                workers.emplace_back(processRows, yb, ye);
            }
        }
        for (auto& th : workers) {
            th.join();
        }
    } else {
        processRows(0, height);
    }
}

std::array<int, 256> computeLuminanceHistogramFromRgba8Premul(const Rgba8View& view)
{
    std::array<int, 256> hist{};
    if (!view.isValid()) {
        return hist;
    }
    const int step = std::max(1, static_cast<int>(std::sqrt(static_cast<double>(view.width) * view.height / 262144.0)));
    for (int y = 0; y < view.height; y += step) {
        const std::uint8_t* row = view.data + static_cast<std::ptrdiff_t>(y) * view.strideBytes;
        for (int x = 0; x < view.width; x += step) {
            const std::uint8_t* px = row + static_cast<std::ptrdiff_t>(x) * 4;
            const std::uint8_t a = px[3];
            if (a == 0) {
                continue;
            }
            std::uint32_t r = px[0];
            std::uint32_t g = px[1];
            std::uint32_t b = px[2];
            if (view.premultiplied && a < 255) {
                r = std::min<std::uint32_t>(255U, (r * 255U) / a);
                g = std::min<std::uint32_t>(255U, (g * 255U) / a);
                b = std::min<std::uint32_t>(255U, (b * 255U) / a);
            }
            const int lum = std::clamp(static_cast<int>(0.299 * r + 0.587 * g + 0.114 * b + 0.5), 0, 255);
            hist[static_cast<std::size_t>(lum)] += 1;
        }
    }
    return hist;
}

} // namespace yh::algo
