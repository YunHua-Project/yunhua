#pragma once

#include "core/PaintDevice.h"

#include <QSize>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>

namespace yh::algo {

// devworld/flattener 展平质量档位
enum class BookCorrectionQuality {
    Fast = 0,    // 单次 Dewarp 展平，速度更快
    Refined = 1, // 水平翻转 TTA + 双次边缘紧框精修（推荐）
};

// devworld/flattener 自动展平结果状态
enum class BookCorrectionStatus {
    Flattened = 0,        // 已完成展平修正并生成输出图像
    NoPage = 1,           // Gate 模型未检测到清晰的书页区域
    InvalidGrid = 2,      // Dewarp 模型预测曲面自相交或越界过多
    TooSmall = 3,         // 检测到的书页区域过小或纵横比异常
    ModelUnavailable = 4, // Flattener ONNX 模型文件缺失或初始化失败
    Failed = 5,           // 推理执行异常
    Cancelled = 6,        // 用户主动取消
};

struct BookCorrectionOptions {
    BookCorrectionQuality quality = BookCorrectionQuality::Fast;
    bool autoOrient = false; // 传统竖排古籍默认关闭，避免 orient.onnx 将竖排栏线误旋 90°；横排页可按需开启
    bool autoSharpen = true;
    int maxSide = 4096;
    int maxPixels = 16000000;
    QString flattenerModelDir; // 留空则自动发现 models/flattener
};

struct BookCorrectionResult {
    BookCorrectionStatus status = BookCorrectionStatus::Failed;
    bool hasOutput = false;
    std::shared_ptr<core::PaintDevice> outputDevice;
    QSize outputSize;

    int rotationCW = 0;         // 顺时针旋正角度（0 / 90 / 180 / 270）
    int passes = 0;             // Dewarp 推理总轮次
    double sharpenAmount = 0.0; // 自适应锐化强度（0 表示未锐化）
    QStringList warnings;       // 朝向置信度不足/边角轻弯等提示
    QString summary;            // 面向用户的中文结果摘要
};

using BookProgressFn = std::function<void(const QString& stage, double fraction)>;

// 基于 devworld/flattener（gate.onnx + orient.onnx + dewarp.onnx）的离线古籍自动展平与朝向修正流水线：
// 1. Gate 模型定位书页区域（多连通域时联合整图 Dewarp 自动融合双页/裂页边界）
// 2. Orient 模型（全局视图 + 高能量文字块）识别并预旋正朝向
// 3. Dewarp 模型（UVDocNet）估算 45×31 致密反向曲面网格，支持缺角补全重算、翻转 TTA 与双次边缘紧框精修
// 4. 展平预览复核朝向（低置信度且非正方向时执行二次展平确认）
// 5. 全分辨率单次原图重采样渲染 + 采样密度自适应亮度锐化
BookCorrectionResult runAutoBookCorrection(
    const core::PaintDevice& srcDevice,
    const QSize& srcSize,
    const BookCorrectionOptions& options = {},
    const BookProgressFn& progressFn = {},
    const std::atomic<bool>* cancelFlag = nullptr);

} // namespace yh::algo
