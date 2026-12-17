#pragma once

#include "algo/BlendMode.h"

#include <cstdint>
#include <vector>

namespace yh::algo {

// 预计算的圆形笔刷径向 Alpha8 印章（缓存后笔刷拖拽全程零 sqrt / cos 开销）
struct RadialBrushMask {
    int size = 0;
    std::vector<std::uint8_t> alpha;
};

// 生成对齐 Photoshop 柔边圆笔刷的径向遮罩（硬度 0..1：余弦平滑过渡；硬度 1.0：1px 抗锯齿硬边）
RadialBrushMask buildRadialBrushMask(int diameterPx, float hardness01);

// 执行单次仿制图章落笔：
// - 以流量 flow01 将取样源像素 srcPatch 累积至笔触级缓冲 strokePaint（严格遵守 PS 笔触级不透明度上限，连续往复涂抹不叠加越界）
// - 以笔触不透明度 strokeOpacity01、选区蒙版 selectionMask 与混合模式 blendMode 合成到 preStroke 上输出 dstLive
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
    std::uint8_t* dstLiveRgba8Premul);

} // namespace yh::algo
