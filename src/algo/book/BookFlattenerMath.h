#pragma once

#include <QString>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace yh::algo::flattener {

struct FlattenerPixels {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> data; // RGBA8 straight, alpha = 255
};

struct FlattenerGrid {
    int rows = 0;
    int cols = 0;
    std::vector<double> data; // rows * cols * 2, interleaved (x, y) in [-1, 1]
};

struct FlattenerPlacement {
    std::array<double, 4> matrix{1.0, 0.0, 0.0, 1.0};
    std::array<double, 2> offset{0.0, 0.0};
    double width = 0.0;
    double height = 0.0;
};

struct FlattenerBox {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    bool valid() const noexcept { return (right - left) >= 2 && (bottom - top) >= 2; }
};

struct FlattenerOrientConfig {
    int globalSize = 256;
    int patchSize = 128;
    int patches = 4;
    int pageLongSide = 1024;
    int energyGrid = 8;
    int padValue = 128;
};

struct FlattenerOrientViews {
    std::vector<float> globalView;
    std::vector<float> patches;
};

struct FlattenerDistortion {
    double bend = 0.0;
    double strain95 = 0.0;
    double strain = 0.0;
    double notch = 0.0;
};

struct Point2D {
    double x = 0.0;
    double y = 0.0;
};

struct CornerFillRestore {
    struct SavedPixel {
        std::size_t byteOffset = 0;
        std::uint8_t r = 0;
        std::uint8_t g = 0;
        std::uint8_t b = 0;
    };
    std::vector<SavedPixel> saved;

    void restore(FlattenerPixels& image) const;
};

FlattenerPlacement wholePlacement(int width, int height) noexcept;
FlattenerPlacement boxPlacement(const FlattenerBox& box, int imgWidth, int imgHeight) noexcept;
FlattenerPlacement turnPlacement(const FlattenerPlacement& p, int k) noexcept;
Point2D placedPoint(const FlattenerPlacement& p, double x, double y) noexcept;

// PyTorch grid_sample: pixel-edge normalized coordinates, border padding -> CHW RGB float32 [0, 1]
std::vector<float> buildModelInput(
    const FlattenerPixels& image,
    const FlattenerPlacement& p,
    int targetH,
    int targetW);

// Separable triangle filter matching torch.nn.functional.interpolate(bilinear, antialias=True)
std::vector<float> buildGateInput(
    const FlattenerPixels& image,
    int targetH,
    int targetW);

std::vector<float> buildMirroredInput(
    const std::vector<float>& chwData,
    int height,
    int width);

FlattenerGrid gridFromCHW(const float* data, int rows, int cols);
FlattenerGrid blendFlipGrid(const FlattenerGrid& grid, const FlattenerGrid& flipped);
FlattenerGrid composeGrid(const FlattenerGrid& grid, const FlattenerPlacement& placement);
FlattenerGrid quarterTurnGrid(const FlattenerGrid& grid, int k);

std::vector<Point2D> gridOutline(const FlattenerGrid& grid, int imgWidth, int imgHeight);
std::vector<Point2D> gridOutlinePolygon(const FlattenerGrid& grid, int imgWidth, int imgHeight);
std::optional<double> estimatePageAngleDeg(const FlattenerGrid& grid, int imgWidth, int imgHeight);
FlattenerPlacement buildTightPlacement(
    const FlattenerGrid& grid,
    int imgWidth,
    int imgHeight,
    double angleDeg,
    double margin = 0.04);

// Gate 连通域检测与裂页融合边界
std::vector<std::vector<int>> findPageComponents(const float* probability, int gateH, int gateW);
std::optional<FlattenerBox> findPageBox(
    const float* probability,
    int gateH,
    int gateW,
    int imgWidth,
    int imgHeight);
bool isGateSplit(const std::vector<std::vector<int>>& components);
std::optional<FlattenerBox> findSplitPageBox(
    const FlattenerGrid& grid,
    const std::vector<std::vector<int>>& components,
    int gateH,
    int gateW,
    int imgWidth,
    int imgHeight);

Point2D sampleGridPoint(const FlattenerGrid& grid, double u, double v) noexcept;
// 返回空字符串表示有效，非空为面向用户的中文错误原因
QString validateGrid(const FlattenerGrid& grid);

// 返回 false 表示书页区域过小或纵横比异常 (too_small)
bool computeOutputSize(
    const FlattenerGrid& grid,
    int srcWidth,
    int srcHeight,
    int maxSide,
    int maxPixels,
    int& outHeight,
    int& outWidth);

// 全分辨率单次原图重采样渲染（多线程加速）
FlattenerPixels renderFlattenedImage(
    const FlattenerPixels& image,
    const FlattenerGrid& grid,
    int outHeight,
    int outWidth);

std::optional<FlattenerDistortion> computeGridDistortion(
    const FlattenerGrid& grid,
    int imgWidth,
    int imgHeight);

std::vector<std::vector<Point2D>> detectCornerGaps(
    const float* probability,
    int gateW,
    int gateH,
    int imgWidth,
    int imgHeight,
    double minGap = 0.004);

CornerFillRestore fillCornerGaps(
    FlattenerPixels& image,
    const std::vector<std::vector<Point2D>>& gaps,
    const float* probability,
    int gateW,
    int gateH);

// Orient 模型视图构建（PIL ITU-R 601 灰度 + 全局视图 + 高梯度方差文字块）
FlattenerOrientViews buildOrientationViews(
    const FlattenerPixels& image,
    const FlattenerPlacement& placement,
    const FlattenerOrientConfig& config);

// 采样密度自适应亮度 Unsharp Mask 锐化（多线程加速）
double computeSharpenAmount(double density) noexcept;
FlattenerPixels sharpenFlattenedImage(const FlattenerPixels& image, double amount);

} // namespace yh::algo::flattener
