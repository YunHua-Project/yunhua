#pragma once

namespace yh::algo {

enum class AutoColorMode {
    AutoLevels,
    AutoWhiteBalance,
    AncientPaperNormalize,
};

struct ColorCorrectionParams {
    float exposure = 0.0f;    // [-2.0, +2.0]
    float contrast = 0.0f;    // [-100, +100]
    float temperature = 0.0f; // [-100, +100]
    float tint = 0.0f;        // [-100, +100]
    float hue = 0.0f;         // [-180, +180]
    float saturation = 0.0f;  // [-100, +100]
    float lightness = 0.0f;   // [-100, +100]
};

} // namespace yh::algo
