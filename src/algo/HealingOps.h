#pragma once

#include "algo/BlendMode.h"

#include <cstdint>

namespace yh::algo {

// Photoshop 污点修复画笔三种核心修复模式
enum class SpotHealingMode {
    ContentAware = 0,   // 内容识别 (多尺度 PatchMatch 纹理合成 + 泊松无缝梯度融合)
    ProximityMatch = 1, // 近似匹配 (邻域环形最优块匹配 + 泊松无缝融合)
    CreateTexture = 2,  // 创建纹理 (调和光照基底 + 高频局部纹理重合成)
};

struct SpotHealingParams {
    SpotHealingMode mode = SpotHealingMode::ContentAware;
    float opacity01 = 1.0f;
    BlendMode blendMode = BlendMode::Normal;
};

// 在紧致局部 ROI 内执行污点修复（纯 CPU 无 UI 依赖，确保 1GB+ 大图毫秒级响应）：
// - srcContextRgba8Premul: 按「对所有图层取样 / 当前图层」合成的上下文参考像素 (预乘 RGBA8, width * height * 4)
// - dstBaseRgba8Premul:    当前待写入目标图层的原始像素 (预乘 RGBA8, width * height * 4；在空白上层非破坏性修复时为全零)
// - strokeMaskAlpha8:      用户涂抹的污点修复笔触蒙版 (Alpha8, width * height)
// - selectionMaskAlpha8:   可选活动选区蒙版 (Alpha8, width * height; nullptr 表示无选区限制)
// - dstOutRgba8Premul:     输出的修复后目标图层像素 (预乘 RGBA8, width * height * 4)
// 返回值：若有效修改了至少一个像素则返回 true，否则返回 false。
bool applySpotHealingRoi(
    const std::uint8_t* srcContextRgba8Premul,
    const std::uint8_t* dstBaseRgba8Premul,
    const std::uint8_t* strokeMaskAlpha8,
    const std::uint8_t* selectionMaskAlpha8,
    int width,
    int height,
    const SpotHealingParams& params,
    std::uint8_t* dstOutRgba8Premul);

// 将在线 AI 模型返回的修复结果图无缝融合至目标图层（支持新图层非破坏性输出与当前图层直接融合）：
// - origContextRgba8Premul: 发送给 AI 前的原始上下文 ROI（用于边缘光影/白平衡自动对齐）
// - dstBaseRgba8Premul:     待写入目标图层的既有像素（写入新图层时传全零缓冲）
// - aiRestoredRgba8Premul:  AI 返回并缩放对齐至 ROI 尺寸的修复结果像素 (预乘 RGBA8)
// - paintedMaskAlpha8:      用户手动涂抹的待修复区域蒙版 (Alpha8)
// - featherRadiusPx:        边缘羽化半径 (0..32 px)
// - seamlessColorMatch:     是否启用边界调和色彩对齐（消除模型轻微色温/亮度漂移接缝）
bool blendAiRestoredRoi(
    const std::uint8_t* origContextRgba8Premul,
    const std::uint8_t* dstBaseRgba8Premul,
    const std::uint8_t* aiRestoredRgba8Premul,
    const std::uint8_t* paintedMaskAlpha8,
    int width,
    int height,
    float opacity01,
    int featherRadiusPx,
    bool seamlessColorMatch,
    std::uint8_t* dstOutRgba8Premul);

} // namespace yh::algo
