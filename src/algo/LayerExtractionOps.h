#pragma once

#include "core/PaintDevice.h"

#include <QSize>
#include <QString>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

namespace yh::algo {

// 古画数字化「多维分层解构」18 项标准提取类型
enum class LayerExtractionKind {
    // 一、影调分层 (3)
    Grayscale = 0,  // 提取灰度（中间调/明度结构）
    Shadows = 1,    // 提取暗部（墨线/阴影）
    Highlights = 2, // 提取高光（亮部/受光面）

    // 二、色彩 / 颜料分色层 (8)
    Red = 3,    // 提取红色（朱砂/胭脂/红衣）
    Orange = 4, // 提取橙色（绢本底色/赭石/肤色）
    Yellow = 5, // 提取黄色（藤黄/金光/托纸露底）
    Green = 6,  // 提取绿色（石绿/莲台/绿衣纹）
    Cyan = 7,   // 提取青色（石青偏青/青绿飘带）
    Blue = 8,   // 提取蓝色（石青/花青）
    Purple = 9, // 提取紫色（紫矿/淡紫点缀）
    White = 10, // 提取白色（铅白/蛤粉/珠饰高光）

    // 三、病害与主体语义层 (7)
    Creases = 11,    // 提取折皱（装裱折痕/长条压痕）
    Missing = 12,    // 提取缺失（颜料脱落/画心缺损）
    Cracks = 13,     // 提取断裂（细长裂隙/撕裂断口）
    Stains = 14,     // 提取污迹（水渍/黄斑/烟熏污斑）
    Damage = 15,     // 提取残损（磨损/综合残损区）
    Subject = 16,    // 提取主体（前景人物/造像分离）
    Biological = 17, // 提取生物病害（虫蛀孔洞/霉斑点）
};

enum class LayerExtractionSource {
    MergedVisible = 0,   // 合并可见图层（推荐，便于连续一键提取多层）
    ActiveLayerOnly = 1, // 仅当前活动图层
};

struct LayerExtractionParams {
    LayerExtractionKind kind = LayerExtractionKind::Red;
    LayerExtractionSource source = LayerExtractionSource::MergedVisible;
    int sensitivity = 50; // 0..100，默认 50：越大提取范围越宽/越灵敏
    int softness = 35;    // 0..100，默认 35：边缘柔和过渡/羽化程度
    bool applyPostEffects = true;
};

struct LayerExtractionResult {
    bool ok = false;
    bool cancelled = false;
    bool empty = true; // 未命中任何可见像素时为 true
    LayerExtractionKind kind = LayerExtractionKind::Red;
    QString suggestedLayerName;
    std::shared_ptr<core::PaintDevice> extractedDevice; // RGBA8_Premultiplied，保留原图像素 + 透明背景
    double coveragePercent = 0.0;                       // 提取像素占画布有效像素百分比
    QString errorMessage;
};

using LayerExtractProgressFn = std::function<void(int percent, const QString& stageText)>;

QString layerExtractionButtonLabel(LayerExtractionKind kind);
QString layerExtractionLayerName(LayerExtractionKind kind);
bool isSpatialLayerExtraction(LayerExtractionKind kind) noexcept;

// 基于源分块画布执行指定类别的分层提取（线程安全，支持多线程分块与大图降采样分析，保留原图像素 + 透明背景）
LayerExtractionResult extractLayerFromPaintDevice(
    const core::PaintDevice& sourceDevice,
    const QSize& canvasSize,
    const LayerExtractionParams& params,
    const LayerExtractProgressFn& onProgress = {},
    const std::atomic<bool>* cancelFlag = nullptr);

} // namespace yh::algo
