#pragma once

#include "algo/matting/AiMattingTypes.h"
#include "core/PaintDevice.h"

#include <QRect>
#include <QSize>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace yh::algo::matting {

struct MattingFullResOutput {
    bool ok = false;
    bool cancelled = false;
    bool empty = true;
    QRect tightBoundsCanvas;
    // Selection 模式输出 8-bit 稀疏分块 Alpha8；图层模式输出预乘 RGBA8Premul 稀疏分块
    std::shared_ptr<core::PaintDevice> alphaMaskDevice;
    std::shared_ptr<core::PaintDevice> foregroundRgbaDevice;
    QString errorMessage;
};

using MattingProgressFn = std::function<void(int percent, const QString& stageText)>;

// 从稀疏分块 PaintDevice 高速读取指定 ROI 的工作分辨率 RGB8 + Alpha8（1GB 大图零全图分配）
bool readRoiWorkingImage(
    const core::PaintDevice& sourceDevice,
    const QSize& canvasSize,
    const QRect& roiCanvasRect,
    int maxWorkingEdge,
    std::vector<std::uint8_t>& outRgb8,
    std::vector<std::uint8_t>& outAlpha8,
    QSize& outWorkingSize);

// 结合 AI 初始概率图 + 用户手动保留/擦除修补层 + 三通道 RGB 引导滤波 / 等距缩扩 / 羽化，输出精修后的 Alpha8 [0..255]
// manualBrushOverride8：可选，与 workingSize 同尺寸；0 = 无手动覆盖，1 = 手动擦除，255 = 手动保留
bool refineMattingAlphaWorking(
    const std::vector<std::uint8_t>& rgb8,
    const std::vector<std::uint8_t>& validAlpha8,
    int w,
    int h,
    const std::vector<float>& aiProb01,
    const std::vector<std::uint8_t>* manualBrushOverride8,
    const MattingRefineParams& params,
    std::vector<std::uint8_t>& outAlpha8);

// 边缘净化（去色溢）：消除半透明过渡带残留的泛黄绢本/宣纸底色，同时严格维持预乘不变量 R,G,B <= A
void decontaminatePremulForeground(
    std::uint8_t* rgba8Premul,
    int w,
    int h,
    int strideBytes,
    int radiusPx = 5);

// 在原图分辨率上生成最终抠图产物（小/中 ROI 直接 1:1 引导精修；超大 ROI 分块无内存暴涨回写）
MattingFullResOutput buildFullResMattingOutput(
    const core::PaintDevice& sourceDevice,
    const QSize& canvasSize,
    const QRect& roiCanvasRect,
    const QSize& workingSize,
    const std::vector<float>& aiProb01,
    const std::vector<std::uint8_t>* manualBrushOverride8,
    const MattingRefineParams& params,
    bool needForegroundRgba,
    const MattingProgressFn& onProgress = {},
    const std::atomic<bool>* cancelFlag = nullptr);

} // namespace yh::algo::matting
