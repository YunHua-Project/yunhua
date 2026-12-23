#pragma once

#include <QSize>

#include <cstdint>

namespace yh::algo {

// 书画「高清修复」目标分辨率预设（与 ai::HdRestoreResolutionPreset 保持一致）
enum class HdTargetResolution {
    Original = 0, // 原尺寸精修（不主动放大，仅对齐 Seedream 合法像素范围）
    Res2K = 1,    // 2K 高清（约 4.19M 像素，保比例对齐 16 倍数）
    Res3K = 2,    // 3K 超清（约 8.29M 像素上限，保比例对齐 16 倍数）
};

// 按豆包 Seedream 5.5 官方分辨率约束 [921,600 .. 8,294,400] 与 16 倍数规则，计算高清修复保比例目标尺寸
QSize computeHdRestoreTargetSize(const QSize& sourceSize, HdTargetResolution preset) noexcept;

// 全局亚像素刚性配准（Phase Correlation 相位相关）：
// 消除 Seedream 整图重绘引入的 1~6px 轻微整体平移，确保分屏卷帘对比与局部擦回 0 抖动
bool alignHdRestoredFullImage(
    const std::uint8_t* refRgba8Premul,
    std::uint8_t* hdRgba8Premul,
    int w,
    int h,
    double* outShiftX = nullptr,
    double* outShiftY = nullptr);

// 低频色调保真锚定（频域分离防偏色）：
// 100% 保留 Seedream 重建的高频墨线、纸绢纤维与微反差清晰度，仅将大尺度低频色温/明度漂移平滑拉回原画包浆基准
bool anchorHdLowFreqToneToOriginal(
    const std::uint8_t* origRgba8Premul,
    std::uint8_t* hdRgba8Premul,
    int w,
    int h,
    float strength01 = 0.85f);

// 「仅当前视口」高清补丁内边缘柔和羽化：
// 仅对严格位于画布内部的视口边界施加平滑余弦渐隐（紧贴画布四边的边缘保持 100% 不透明），消除缩小查看时的矩形接缝
void applyViewportEdgeFeatherAlpha(
    std::uint8_t* patchRgba8Premul,
    int w,
    int h,
    int strideBytes,
    bool featherLeft,
    bool featherTop,
    bool featherRight,
    bool featherBottom,
    int featherPx = 28);

} // namespace yh::algo
