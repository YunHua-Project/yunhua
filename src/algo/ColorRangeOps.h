#pragma once

#include "core/ColorTypes.h"

#include <QPoint>
#include <QPointF>
#include <QSize>

#include <cstdint>
#include <vector>

namespace yh::algo {

// Photoshop「选择 -> 色彩范围」采样模式
enum class ColorRangeSelectMode {
    SampledColors = 0, // 取样颜色（PS ICC D50 8-bit Lab 包围盒 + 线性容差衰减 + 本地化颜色簇）
    Reds,              // 红色
    Yellows,           // 黄色
    Greens,            // 绿色
    Cyans,             // 青色
    Blues,             // 蓝色
    Magentas,          // 洋红
    Highlights,        // 高光
    Midtones,          // 中间调
    Shadows,           // 阴影
};

// 预览渲染模式（对齐 PS 色彩范围对话框「选区预览」下拉项）
enum class ColorRangePreviewMode {
    SelectionMask = 0, // 黑白选区蒙版（白=选中，黑=未选）
    OriginalImage,     // 原始图像
    BlackMatte,        // 黑色杂边
    WhiteMatte,        // 白色杂边
    QuickMask,         // 快速蒙版（红色半透明未选区遮罩）
};

struct ColorRangeSample {
    core::Rgba8 color{128, 128, 128, 255}; // 非预乘 sRGB 取样色
    QPointF normalizedPos{0.5, 0.5};       // 归一化画布坐标 [0,1]x[0,1]（供本地化颜色簇使用）
};

struct ColorRangeParams {
    ColorRangeSelectMode mode = ColorRangeSelectMode::SampledColors;
    int fuzziness = 40;               // 颜色容差：取样颜色 0..200；高光/中间调/阴影 0..100
    bool localizedClusters = false;   // 本地化颜色簇（按空间距离衰减）
    int localizedRangePercent = 100;  // 本地化范围 1..100%
    int highlightMin = 190;           // 高光亮度下限 0..255
    int shadowMax = 65;               // 阴影亮度上限 0..255
    int midtoneLow = 85;              // 中间调亮度下限 0..255
    int midtoneHigh = 170;            // 中间调亮度上限 0..255
    bool invert = false;              // 反向选区
    std::vector<ColorRangeSample> samples;
};

// Photoshop 内部 8-bit Lab 表示：L ∈ [0, 255] (= L* * 2.55), a ∈ [-128, 127], b ∈ [-128, 127]
struct CieLab {
    float l = 0.0f;
    float a = 0.0f;
    float b = 0.0f;
};

struct ColorRangeBlockFlags {
    bool anyNonZero = false;
    bool allOpaque = true;
};

// 预编译只读色彩范围评估器：多线程完全无锁复用，基于 L1 驻留查找表消除逐像素 cbrt 开销
class PreparedColorRangeEvaluator {
public:
    PreparedColorRangeEvaluator(const ColorRangeParams& params, const QSize& fullCanvasSize);

    ColorRangeBlockFlags evaluateBlock(
        const std::uint8_t* srcRgba8Premul,
        int width,
        int height,
        int srcStrideBytes,
        const QPoint& regionOrigin,
        std::uint8_t* dstAlpha8,
        int dstStrideBytes) const noexcept;

    bool isInvert() const noexcept { return m_invert; }

private:
    struct SeedData {
        float l = 0.0f;
        float a = 0.0f;
        float b = 0.0f;
        float nx = 0.5f;
        float ny = 0.5f;
    };

    ColorRangeSelectMode m_mode = ColorRangeSelectMode::SampledColors;
    bool m_localized = false;
    bool m_invert = false;
    bool m_hasSamples = false;

    // PS ClrR 非本地化模式：所有取样点在 PS 8-bit Lab 空间的轴对齐包围盒 [min, max]
    float m_minL = 0.0f;
    float m_maxL = 0.0f;
    float m_minA = 0.0f;
    float m_maxA = 0.0f;
    float m_minB = 0.0f;
    float m_maxB = 0.0f;

    float m_radius = 0.0f;
    float m_radiusSq = 0.0f;
    float m_invRadius = 0.0f;
    bool m_exactMatchOnly = false;

    float m_invCanvasW = 0.0f;
    float m_invCanvasH = 0.0f;
    float m_locInner = 0.0f;
    float m_locOuter = 1.0f;
    float m_locOuterSq = 1.0f;
    float m_invLocSpan = 1.0f;

    float m_tonalRamp = 1.0f;
    float m_invTonalRamp = 1.0f;
    float m_hiMin = 190.0f;
    float m_shMax = 65.0f;
    float m_midLow = 85.0f;
    float m_midHigh = 170.0f;

    std::vector<SeedData> m_seeds;
};

// sRGB8 -> Photoshop ICC D50 8-bit Lab (L ∈ [0..255], a/b ∈ [-128..127])，双 LUT 极速转换
CieLab srgb8ToLab(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept;

// 便捷单次调用接口（供预览与轻量块直接评估）
void evaluateColorRangeBuffer(
    const std::uint8_t* srcRgba8Premul,
    int width,
    int height,
    int srcStrideBytes,
    const QSize& fullCanvasSize,
    const QPoint& regionOrigin,
    const ColorRangeParams& params,
    std::uint8_t* dstAlpha8,
    int dstStrideBytes);

// 将源预览图与计算得到的 Alpha8 选区合成为指定预览样式（供 ColorRangeDialog 与主画布实时 60 FPS 刷新）
void renderColorRangePreviewRgba8(
    const std::uint8_t* srcRgba8Premul,
    const std::uint8_t* alpha8Mask,
    int width,
    int height,
    int srcStrideBytes,
    int maskStrideBytes,
    ColorRangePreviewMode previewMode,
    std::uint8_t* dstRgba8,
    int dstStrideBytes);

} // namespace yh::algo
