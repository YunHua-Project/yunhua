#pragma once

#include "core/PaintDevice.h"

#include <QSize>
#include <QString>

#include <opencv2/core.hpp>

#include <memory>

namespace yh::algo::book_algo {

// 自动发现离线 ONNX 模型路径（优先 YH_MODELS_DIR -> 可执行目录/models -> 项目 resources/models）
QString resolveDefaultDetModelPath();
QString resolveDefaultFlattenerModelDir();

// 从稀疏分块 PaintDevice 高速读取 RGB8 分析图（按 maxEdge 等比缩放，透明像素按 bgGray 合成白/暗底）
cv::Mat readDeviceAsRgb8(
    const core::PaintDevice& device,
    const QSize& imageSize,
    int maxEdge = 0,
    std::uint8_t bgGray = 255);

// 从 PaintDevice 按指定精确尺寸读取 RGB8 图像（用于 ONNX 模型固定/对齐输入）
cv::Mat readDeviceAsExactRgb8(
    const core::PaintDevice& device,
    const QSize& imageSize,
    int targetW,
    int targetH,
    std::uint8_t bgGray = 255);

// 读取完整预乘 RGBA8 图像到 OpenCV Mat（CV_8UC4）
cv::Mat readDeviceAsRgba8Premul(
    const core::PaintDevice& device,
    const QSize& imageSize);

// 将 CV_8UC4（预乘 RGBA8）写入新的稀疏分块 PaintDevice（自动校验预乘不变量 R,G,B <= A）
std::shared_ptr<core::PaintDevice> writeRgba8PremulToDevice(const cv::Mat& rgba8);

// 使用 ch_PP-OCRv5_mobile_det.onnx 在指定最大边尺度下推理原生概率图 (th x tw, CV_32FC1)
bool inferTextProbAtScale(
    const cv::Mat& srcRgb8,
    int maxSide,
    const QString& detModelPath,
    cv::Mat& outProb32F,
    int& outTw,
    int& outTh);

// 使用 ch_PP-OCRv5_mobile_det.onnx 推理文字概率图并双线性重采样至目标分析尺寸 (targetH x targetW, CV_32FC1)
bool inferTextProbabilityMap(
    const cv::Mat& srcRgb8,
    int targetW,
    int targetH,
    const QString& detModelPath,
    cv::Mat& outProb32F,
    int maxSide = 736);

} // namespace yh::algo::book_algo
