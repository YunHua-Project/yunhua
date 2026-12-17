#pragma once

#include "algo/AutoColorOps.h"

#include <QString>

#include <array>
#include <cstdint>
#include <vector>

namespace yh::algo {

// 非破坏性手动调色调整层类型
enum class ColorGradingLayerType {
    BrightnessContrast = 0,
    Curves = 1,
    HueSaturation = 2,
    SelectiveColor = 3,
};

// 1. Photoshop 风格「亮度/对比度」参数
struct BrightnessContrastParams {
    int brightness = 0; // -150 .. +150
    int contrast = 0;   // -50 .. +100
    bool useLegacy = false;

    bool isIdentity() const noexcept { return brightness == 0 && contrast == 0; }
    bool operator==(const BrightnessContrastParams& o) const noexcept
    {
        return brightness == o.brightness && contrast == o.contrast && useLegacy == o.useLegacy;
    }
    bool operator!=(const BrightnessContrastParams& o) const noexcept { return !(*this == o); }
};

// 2. Photoshop 风格「曲线」参数（RGB 复合 + R/G/B 单通道）
enum class CurveChannel {
    Rgb = 0,
    Red = 1,
    Green = 2,
    Blue = 3,
};

struct CurvePoint {
    int x = 0; // 输入 0..255
    int y = 0; // 输出 0..255

    bool operator==(const CurvePoint& o) const noexcept { return x == o.x && y == o.y; }
    bool operator!=(const CurvePoint& o) const noexcept { return !(*this == o); }
};

struct CurvesParams {
    std::array<std::vector<CurvePoint>, 4> channels = {{
        {{0, 0}, {255, 255}},
        {{0, 0}, {255, 255}},
        {{0, 0}, {255, 255}},
        {{0, 0}, {255, 255}},
    }};

    const std::vector<CurvePoint>& points(CurveChannel ch) const noexcept
    {
        return channels[static_cast<std::size_t>(ch)];
    }
    std::vector<CurvePoint>& points(CurveChannel ch) noexcept
    {
        return channels[static_cast<std::size_t>(ch)];
    }
    bool isChannelIdentity(CurveChannel ch) const noexcept;
    bool isIdentity() const noexcept;
    bool operator==(const CurvesParams& o) const noexcept { return channels == o.channels; }
    bool operator!=(const CurvesParams& o) const noexcept { return !(*this == o); }
};

// 3. Photoshop 风格「色相/饱和度」参数（全图 + 6 个可自定义色相范围的分色通道）
enum class HueSatChannel {
    Master = 0,
    Reds = 1,
    Yellows = 2,
    Greens = 3,
    Cyans = 4,
    Blues = 5,
    Magentas = 6,
};

struct HueRange {
    int outerLeft = 315;  // 0..359° 左侧羽化起点（权重 0%）
    int innerLeft = 345;  // 0..359° 核心区间起点（权重 100%）
    int innerRight = 15;  // 0..359° 核心区间终点（权重 100%）
    int outerRight = 45;  // 0..359° 右侧羽化终点（权重 0%）

    bool operator==(const HueRange& o) const noexcept
    {
        return outerLeft == o.outerLeft && innerLeft == o.innerLeft
            && innerRight == o.innerRight && outerRight == o.outerRight;
    }
    bool operator!=(const HueRange& o) const noexcept { return !(*this == o); }
};

HueRange defaultHueRangeForChannel(HueSatChannel ch) noexcept;
float evaluateHueRangeWeight(float hueDeg, const HueRange& range) noexcept;

struct HueSatChannelValues {
    int hue = 0;        // -180 .. +180
    int saturation = 0; // -100 .. +100
    int lightness = 0;  // -100 .. +100
    bool hasCustomRange = false;
    HueRange range;

    bool isIdentity() const noexcept { return hue == 0 && saturation == 0 && lightness == 0; }
    bool operator==(const HueSatChannelValues& o) const noexcept
    {
        return hue == o.hue && saturation == o.saturation && lightness == o.lightness
            && hasCustomRange == o.hasCustomRange && (!hasCustomRange || range == o.range);
    }
    bool operator!=(const HueSatChannelValues& o) const noexcept { return !(*this == o); }
};

struct HueSaturationParams {
    std::array<HueSatChannelValues, 7> channels = {};

    const HueSatChannelValues& channel(HueSatChannel ch) const noexcept
    {
        return channels[static_cast<std::size_t>(ch)];
    }
    HueSatChannelValues& channel(HueSatChannel ch) noexcept
    {
        return channels[static_cast<std::size_t>(ch)];
    }
    HueRange effectiveRange(HueSatChannel ch) const noexcept
    {
        const HueSatChannelValues& v = channel(ch);
        return v.hasCustomRange ? v.range : defaultHueRangeForChannel(ch);
    }
    bool isIdentity() const noexcept;
    bool operator==(const HueSaturationParams& o) const noexcept { return channels == o.channels; }
    bool operator!=(const HueSaturationParams& o) const noexcept { return !(*this == o); }
};

// 4. Photoshop 风格「可选颜色」参数（9 色域 + 相对/绝对模式）
enum class SelectiveColorChannel {
    Reds = 0,
    Yellows = 1,
    Greens = 2,
    Cyans = 3,
    Blues = 4,
    Magentas = 5,
    Whites = 6,
    Neutrals = 7,
    Blacks = 8,
};

struct SelectiveColorChannelValues {
    int cyan = 0;    // -100 .. +100 (%)
    int magenta = 0; // -100 .. +100 (%)
    int yellow = 0;  // -100 .. +100 (%)
    int black = 0;   // -100 .. +100 (%)

    bool isIdentity() const noexcept
    {
        return cyan == 0 && magenta == 0 && yellow == 0 && black == 0;
    }
    bool operator==(const SelectiveColorChannelValues& o) const noexcept
    {
        return cyan == o.cyan && magenta == o.magenta && yellow == o.yellow && black == o.black;
    }
    bool operator!=(const SelectiveColorChannelValues& o) const noexcept { return !(*this == o); }
};

struct SelectiveColorParams {
    std::array<SelectiveColorChannelValues, 9> channels = {};
    bool absolute = false; // false = 相对（PS 默认），true = 绝对

    const SelectiveColorChannelValues& channel(SelectiveColorChannel ch) const noexcept
    {
        return channels[static_cast<std::size_t>(ch)];
    }
    SelectiveColorChannelValues& channel(SelectiveColorChannel ch) noexcept
    {
        return channels[static_cast<std::size_t>(ch)];
    }
    bool isIdentity() const noexcept;
    bool operator==(const SelectiveColorParams& o) const noexcept
    {
        return channels == o.channels && absolute == o.absolute;
    }
    bool operator!=(const SelectiveColorParams& o) const noexcept { return !(*this == o); }
};

// 单个非破坏性调色调整层
struct ColorGradingLayer {
    QString id;
    QString name;
    ColorGradingLayerType type = ColorGradingLayerType::BrightnessContrast;
    bool enabled = true;
    int opacity = 100; // 0..100 (%)

    BrightnessContrastParams brightnessContrast;
    CurvesParams curves;
    HueSaturationParams hueSaturation;
    SelectiveColorParams selectiveColor;

    bool isIdentity() const noexcept;
    bool operator==(const ColorGradingLayer& o) const noexcept;
    bool operator!=(const ColorGradingLayer& o) const noexcept { return !(*this == o); }
};

// 有序非破坏性调色堆栈（按索引 0 -> back 顺序依次求值）
struct ColorGradingStack {
    std::vector<ColorGradingLayer> layers;
    bool previewEnabled = true;

    bool hasActiveEffect() const noexcept;
    bool operator==(const ColorGradingStack& o) const noexcept
    {
        return previewEnabled == o.previewEnabled && layers == o.layers;
    }
    bool operator!=(const ColorGradingStack& o) const noexcept { return !(*this == o); }
};

QString colorGradingLayerTypeName(ColorGradingLayerType type);
QString curveChannelName(CurveChannel ch);
QString hueSatChannelName(HueSatChannel ch);
QString selectiveColorChannelName(SelectiveColorChannel ch);

// Fritsch-Carlson 单调三次 Hermite 样条（完全匹配 Photoshop 曲线无过冲插值）
std::array<float, 256> evaluateCurveLut(const std::vector<CurvePoint>& controlPoints);

// 一键创建 PS 标准四段式非破坏性调色组（曲线 + 亮度/对比度 + 色相/饱和度 + 可选颜色）
ColorGradingStack createStandardColorGradingStack();

// 将当前调色栈烘焙为 33x33x33 浮点 3D LUT（供 60FPS 视口实时预览）
AutoColorLut3D buildColorGradingLut3D(const ColorGradingStack& stack);

// 单像素精确求值
void applyColorGradingStackToRgb(
    float r,
    float g,
    float b,
    const ColorGradingStack& stack,
    float& outR,
    float& outG,
    float& outB);

Rgb8 applyColorGradingStackToRgb8(Rgb8 rgb, const ColorGradingStack& stack);

// 多线程就地精确求值到预乘 RGBA8 缓冲区（供烘焙入层与全分辨率无损导出）
void applyColorGradingStackToRgba8Premul(
    std::uint8_t* rgba8Premul,
    int width,
    int height,
    int strideBytes,
    const ColorGradingStack& stack);

// 计算 256 级亮度直方图（用于曲线编辑器背景）
std::array<int, 256> computeLuminanceHistogramFromRgba8Premul(const Rgba8View& view);

} // namespace yh::algo
