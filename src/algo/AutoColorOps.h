#pragma once

#include <QPointF>
#include <QRect>
#include <QSize>
#include <QString>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace yh::algo {

// 无 GUI 依赖的 8-bit 线性/sRGB 三通道颜色（严守 yunhua_algo 零 QtGui 原则）
struct Rgb8 {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;

    constexpr bool operator==(const Rgb8& rhs) const noexcept
    {
        return r == rhs.r && g == rhs.g && b == rhs.b;
    }
    constexpr bool operator!=(const Rgb8& rhs) const noexcept { return !(*this == rhs); }
};

struct HsbColor {
    double h = 0.0; // [0, 360)
    double s = 0.0; // [0, 100]
    double b = 0.0; // [0, 100]
};

struct CmykColor {
    double c = 0.0; // [0, 100]
    double m = 0.0; // [0, 100]
    double y = 0.0; // [0, 100]
    double k = 0.0; // [0, 100]
};

// 24 色卡官方标准版本
enum class ColorCardStandard {
    CalibriteClassicNew = 0,       // Calibrite / X-Rite Classic 24 色卡（2014 年 11 月后新版）
    ColorCheckerClassicLegacy = 1, // 经典 Macbeth ColorChecker 24 色卡（2014 年 11 月前旧版）
};

// OpenCV CCM 拟合模型
enum class AutoCalibrationModelType {
    PolyLinearCcm3x3 = 0,    // 三阶色彩多项式线性化 + CCM 3x3（推荐）
    LogPolyLinearCcm3x3 = 1, // 对数多项式线性化 + CCM 3x3
    GammaCcm3x3 = 2,         // Gamma 2.2 线性化 + CCM 3x3（稳健）
    GammaCcm4x3 = 3,         // Gamma 2.2 线性化 + CCM 4x3（含黑电平偏移）
};

// CCM 优化距离度量
enum class AutoCalibrationDistanceMetric {
    Cie2000 = 0,      // CIE ΔE2000 感知色差最优
    RgbEuclidean = 1, // RGB 欧氏距离（快速）
};

struct AutoColorCalibrationOptions {
    ColorCardStandard standard = ColorCardStandard::CalibriteClassicNew;
    AutoCalibrationModelType modelType = AutoCalibrationModelType::PolyLinearCcm3x3;
    AutoCalibrationDistanceMetric distanceMetric = AutoCalibrationDistanceMetric::Cie2000;
    bool excludeSaturatedPatches = true;
};

struct ColorCardPatchSpec {
    int index = 0; // 1..24
    QString code;  // A1..F4
    QString nameZh;
    QString nameEn;
    std::array<double, 3> refLabD50{0.0, 0.0, 0.0};
    Rgb8 refSrgb;
};

struct ColorCardPatchSample {
    int index = 0; // 1..24
    QPointF centerImg;
    Rgb8 measuredRgb;
    Rgb8 correctedRgb;
    Rgb8 referenceRgb;
    double deltaEBefore = 0.0;
    double deltaEAfter = 0.0;
    bool saturated = false;
};

struct DetectedColorCard {
    bool found = false;
    std::array<QPointF, 4> cornersImg{};      // 顺时针外框角点：TL(A1), TR(F1), BR(F4), BL(A4)
    std::array<QPointF, 24> patchCentersImg{}; // 24 个色块中心（全分辨率画布坐标）
    double confidence = 0.0;
    QString statusMessage;
};

// 33x33x33 三维色彩查找表（非破坏性 60FPS 视口预览 + 烘焙写入）
struct AutoColorLut3D {
    static constexpr int kGridSize = 33;
    static constexpr std::size_t kExpectedFloatCount =
        static_cast<std::size_t>(kGridSize) * kGridSize * kGridSize * 3U;

    // 内存排布：((b * N + g) * N + r) * 3 + ch，值域 [0, 1]
    std::vector<float> lutRgbData;
    QString cardStandardName;
    QString modelMethodName;
    double meanDeltaEBefore = 0.0;
    double meanDeltaEAfter = 0.0;
    double maxDeltaEAfter = 0.0;

    bool isValid() const noexcept { return lutRgbData.size() == kExpectedFloatCount; }
    void clear()
    {
        lutRgbData.clear();
        cardStandardName.clear();
        modelMethodName.clear();
        meanDeltaEBefore = 0.0;
        meanDeltaEAfter = 0.0;
        maxDeltaEAfter = 0.0;
    }
};

struct AutoColorCalibrationResult {
    bool success = false;
    QString errorMessage;
    QString warningMessage;
    DetectedColorCard detection;
    AutoColorLut3D lut;
    std::array<ColorCardPatchSample, 24> patches{};
    double meanDeltaEBefore = 0.0;
    double meanDeltaEAfter = 0.0;
    double maxDeltaEBefore = 0.0;
    double maxDeltaEAfter = 0.0;
    double grayBalanceErrorBefore = 0.0;
    double grayBalanceErrorAfter = 0.0;
};

// 只读 RGBA8 图像视图（供无拷贝直读传参，默认预乘格式以匹配 PaintDevice）
struct Rgba8View {
    const std::uint8_t* data = nullptr;
    int width = 0;
    int height = 0;
    int strideBytes = 0;
    bool premultiplied = true;

    bool isValid() const noexcept
    {
        return data != nullptr && width > 0 && height > 0 && strideBytes >= width * 4;
    }
};

// 按需读取全分辨率局部区域的回调（避免对 1GB+ TIF 分配整图缓存）
using RegionSampleFn = std::function<bool(
    const QRect& fullResRect,
    std::vector<std::uint8_t>& outRgba8Premul,
    int& outStrideBytes)>;

using AutoCalibProgressFn = std::function<void(const QString& stage, double fraction01)>;

// 名称与标准参考色表
QString colorCardStandardName(ColorCardStandard standard);
QString autoCalibrationModelTypeName(AutoCalibrationModelType modelType);
QString autoCalibrationDistanceMetricName(AutoCalibrationDistanceMetric metric);
const std::array<ColorCardPatchSpec, 24>& colorCardReferenceSpecs(ColorCardStandard standard);

// 色彩空间转换与 CIE ΔE2000 感知色差
std::array<double, 3> srgbToLabD50(double r01, double g01, double b01) noexcept;
Rgb8 labD50ToSrgb(double L, double a, double b) noexcept;
double computeCiede2000(const std::array<double, 3>& lab1, const std::array<double, 3>& lab2) noexcept;
HsbColor rgbToHsb(Rgb8 rgb) noexcept;
Rgb8 hsbToRgb(const HsbColor& hsb) noexcept;
CmykColor rgbToCmyk(Rgb8 rgb) noexcept;
Rgb8 cmykToRgb(const CmykColor& cmyk) noexcept;

// 24 色卡几何辅助
std::array<QPointF, 24> computeColorCardPatchCenters(const std::array<QPointF, 4>& cornersImg);
std::array<QPointF, 4> rotateColorCardCorners90Cw(const std::array<QPointF, 4>& cornersImg) noexcept;

// 自动检测 24 色卡（支持缩略全图快检 + 1GB 大图边缘高清分块扫描 + 用户 ROI 框选）
DetectedColorCard detectColorCardMultiStage(
    const QSize& fullImageSize,
    const Rgba8View& overviewView,
    const RegionSampleFn& readFullResRegion,
    const std::optional<QRect>& searchRoiFullRes = std::nullopt,
    const AutoCalibProgressFn& onProgress = {});

// 按已知 4 角点执行高清 13x13 截尾均值采样 + OpenCV CCM 拟合 + 33x33x33 3D LUT 烘焙
AutoColorCalibrationResult calibrateFromColorCardCorners(
    const QSize& fullImageSize,
    const RegionSampleFn& readFullResRegion,
    const std::array<QPointF, 4>& cornersFullRes,
    const AutoColorCalibrationOptions& options = {},
    const AutoCalibProgressFn& onProgress = {});

// 端到端自动检测并校色
AutoColorCalibrationResult runAutoColorCalibration(
    const QSize& fullImageSize,
    const Rgba8View& overviewView,
    const RegionSampleFn& readFullResRegion,
    const AutoColorCalibrationOptions& options = {},
    const std::optional<QRect>& searchRoiFullRes = std::nullopt,
    const AutoCalibProgressFn& onProgress = {});

// 单色块 24 锚点正则化高斯 RBF 残差平滑扭曲（实时微调 33x33x33 3D LUT，< 2ms）
AutoColorCalibrationResult applyPatchTweaksToCalibrationResult(
    const AutoColorCalibrationResult& baseResult,
    const std::array<Rgb8, 24>& targetCorrectedRgb,
    ColorCardStandard standard);

// 单像素三线性 3D LUT 求值
void evaluateAutoColorLut3D(const AutoColorLut3D& lut, float& r, float& g, float& b) noexcept;

// 多线程就地将 3D LUT 应用到预乘 RGBA8 缓冲区（跳过完全透明像素，支持 0..1 强度混合）
void applyAutoColorLutToRgba8Premul(
    std::uint8_t* rgba8Premul,
    int width,
    int height,
    int strideBytes,
    const AutoColorLut3D& lut,
    float strength01);

// 在无头预乘 RGBA8 画布上渲染标准物理比例 Calibrite/Macbeth 24 色卡（供自动化测试与样例生成）
void renderSyntheticColorCardRgba8Premul(
    std::uint8_t* rgba8Premul,
    int width,
    int height,
    int strideBytes,
    const QRect& cardBounds,
    ColorCardStandard standard = ColorCardStandard::CalibriteClassicNew);

} // namespace yh::algo
