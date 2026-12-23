#pragma once

#include "algo/BlendMode.h"

#include <cstdint>
#include <vector>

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

// 高保真重采样预乘 RGBA8 图像（放大采用 Lanczos4 锐利保边，缩小采用 Area 抗锯齿面积平均）
bool resizeRgba8Premul(
    const std::uint8_t* srcRgba8Premul,
    int srcWidth,
    int srcHeight,
    int srcStrideBytes,
    int dstWidth,
    int dstHeight,
    std::uint8_t* dstRgba8Premul,
    int dstStrideBytes);

// 基于未涂抹区域高通结构对 AI 返回的局部 ROI 做亚像素配准（相位相关初估计 + 掩码高斯牛顿平移/微缩放精化）：
// - 消除生成式图像编辑模型常见的 1..12px 轻微偏移或微缩放，避免墨线与纹理在蒙版边缘错位/重影；
// - 仅当未涂抹区高通相似度确实提升时才应用重采样，否则原样拷贝并返回 false。
bool alignAiRestoredRoi(
    const std::uint8_t* origContextRgba8Premul,
    const std::uint8_t* aiRestoredRgba8Premul,
    const std::uint8_t* paintedMaskAlpha8,
    int width,
    int height,
    std::uint8_t* alignedOutRgba8Premul,
    double* outShiftX = nullptr,
    double* outShiftY = nullptr);

struct MaskClusterBox {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

// 对涂抹蒙版执行连通域分析与空间邻近聚类（用于 1GB 大图多处分散涂抹自动分块修复）：
// - 先通过 OpenCV connectedComponentsWithStats 找出所有独立涂抹连通域；
// - 将间距 <= mergeGapPx 且合并后主跨度 <= maxMergedSpanPx 的邻近连通域聚为一块；
// - 返回按从上到下、从左到右排序的各分块包围盒（相对于 maskAlpha8 左上角）。
std::vector<MaskClusterBox> clusterPaintedMaskComponents(
    const std::uint8_t* maskAlpha8,
    int width,
    int height,
    int mergeGapPx = 220,
    int maxMergedSpanPx = 1200);

// 将在线 AI 模型返回的修复结果图无缝融合至目标图层（支持新图层非破坏性输出与当前图层直接融合）：
// - origContextRgba8Premul: 发送给 AI 前的原始上下文 ROI（用于边缘低频光影/白平衡自动对齐）
// - dstBaseRgba8Premul:     待写入目标图层的既有像素（写入新图层时传全零缓冲）
// - aiRestoredRgba8Premul:  AI 返回并缩放对齐至 ROI 尺寸的修复结果像素 (预乘 RGBA8)
// - paintedMaskAlpha8:      用户手动涂抹的待修复区域蒙版 (Alpha8)
// - featherRadiusPx:        边缘羽化半径 (0..32 px)
// - seamlessColorMatch:     是否启用低频边界调和色彩对齐（消除模型轻微色温/亮度漂移接缝）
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
