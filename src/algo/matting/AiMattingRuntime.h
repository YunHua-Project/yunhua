#pragma once

#include "algo/matting/AiMattingTypes.h"

#include <QString>

#include <cstdint>
#include <vector>

namespace yh::algo::matting {

// 自动查找本地 EdgeSAM 3x ONNX 模型（优先 YH_MODELS_DIR -> 可执行目录/models/matting -> resources/models/matting）
QString resolveDefaultEdgeSamEncoderPath();
QString resolveDefaultEdgeSamDecoderPath();

// 快速校验本地交互抠图模型是否就绪
bool isInteractiveMattingModelReady(QString* missingReasonOut = nullptr);

// 阶段 1A：对局部/全图工作区 RGB8 执行 EdgeSAM 3x 图像编码（单次编码，后续点击复用 embedding）
bool encodeInteractiveMattingRoi(
    const std::uint8_t* rgb8,
    const std::uint8_t* validAlpha8,
    int workingW,
    int workingH,
    const QRect& roiCanvasRect,
    MattingEncodedRoi& outEncoded,
    QString* errorOut = nullptr,
    const QString& encoderPathOverride = {});

// 阶段 1B：基于已缓存 embedding 与点/框提示在 <30ms 内实时解码前景概率图 [0..1] (workingH x workingW)
bool decodeInteractiveMattingPrompts(
    const MattingEncodedRoi& encoded,
    const MattingPromptSet& prompts,
    int maskVariant,
    std::vector<float>& outProb01,
    float* outScore = nullptr,
    int* outSelectedVariant = nullptr,
    QString* errorOut = nullptr,
    const QString& decoderPathOverride = {});

} // namespace yh::algo::matting
