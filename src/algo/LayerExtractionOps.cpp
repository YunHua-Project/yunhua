#include "algo/LayerExtractionOps.h"

#include "core/Tile.h"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <thread>
#include <utility>
#include <vector>

namespace yh::algo {

namespace {

inline float clamp01(float v) noexcept
{
    return std::clamp(v, 0.0f, 1.0f);
}

inline float smoothstep(float edge0, float edge1, float x) noexcept
{
    if (edge1 <= edge0 + 1e-6f) {
        return (x >= edge1) ? 1.0f : 0.0f;
    }
    const float t = clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}

inline void rgbToHsvDeg(float r, float g, float b, float& hDeg, float& s, float& v) noexcept
{
    const float maxC = std::max({r, g, b});
    const float minC = std::min({r, g, b});
    const float delta = maxC - minC;
    v = maxC;
    s = (maxC > 1e-6f) ? (delta / maxC) : 0.0f;

    if (delta <= 1e-6f) {
        hDeg = 0.0f;
        return;
    }
    float h = 0.0f;
    if (maxC == r) {
        h = 60.0f * std::fmod((g - b) / delta, 6.0f);
    } else if (maxC == g) {
        h = 60.0f * ((b - r) / delta + 2.0f);
    } else {
        h = 60.0f * ((r - g) / delta + 4.0f);
    }
    if (h < 0.0f) {
        h += 360.0f;
    }
    hDeg = h;
}

// 计算色相 hDeg 到闭区间 [hStart, hEnd]（支持跨 0° 环绕，如 [346, 16]）的最短圆周角距
inline float hueDistanceToBand(float hDeg, float hStart, float hEnd) noexcept
{
    auto normDeg = [](float d) noexcept {
        float m = std::fmod(d, 360.0f);
        return (m < 0.0f) ? (m + 360.0f) : m;
    };
    const float h = normDeg(hDeg);
    const float a = normDeg(hStart);
    const float b = normDeg(hEnd);

    const bool inside = (a <= b) ? (h >= a && h <= b) : (h >= a || h <= b);
    if (inside) {
        return 0.0f;
    }

    auto circDist = [](float x, float y) noexcept {
        const float d = std::fabs(x - y);
        return std::min(d, 360.0f - d);
    };
    return std::min(circDist(h, a), circDist(h, b));
}

struct HueBandSpec {
    float hStart = 0.0f;
    float hEnd = 0.0f;
    float minSatBase = 0.10f;
    float minValBase = 0.06f;
};

HueBandSpec hueBandForColorKind(LayerExtractionKind kind) noexcept
{
    // 针对中国传统绢本/纸本重彩矿物颜料校准的色相区间：
    // 红(朱砂/胭脂/粉莲)、橙(老化绢底/赭石/肤色)、黄(藤黄/露底托纸)、
    // 绿(石绿/莲台)、青(石青偏青/飘带)、蓝(石青/花青)、紫(紫矿)
    switch (kind) {
    case LayerExtractionKind::Red:
        return {344.0f, 16.0f, 0.11f, 0.06f};
    case LayerExtractionKind::Orange:
        return {17.0f, 44.0f, 0.12f, 0.08f};
    case LayerExtractionKind::Yellow:
        return {45.0f, 70.0f, 0.11f, 0.12f};
    case LayerExtractionKind::Green:
        return {71.0f, 152.0f, 0.08f, 0.06f};
    case LayerExtractionKind::Cyan:
        return {153.0f, 200.0f, 0.08f, 0.06f};
    case LayerExtractionKind::Blue:
        return {196.0f, 255.0f, 0.08f, 0.06f};
    case LayerExtractionKind::Purple:
        return {256.0f, 336.0f, 0.09f, 0.06f};
    default:
        return {0.0f, 0.0f, 0.10f, 0.06f};
    }
}

// 计算单像素（已解预乘直通 RGB in [0,1]）对影调/色彩类的软提取权重 [0, 1]
inline float evaluatePointMaskWeight(
    float r,
    float g,
    float b,
    LayerExtractionKind kind,
    float sens01,
    float soft01) noexcept
{
    const float luma = 0.299f * r + 0.587f * g + 0.114f * b;

    if (kind == LayerExtractionKind::Grayscale) {
        // 中间调/灰度结构层次（对标 PS 色彩范围「中间调」，与暗部/高光自然衔接）
        const float halfWidth = 0.14f + 0.30f * sens01;
        const float feather = 0.05f + 0.22f * soft01;
        const float dist = std::fabs(luma - 0.50f);
        return 1.0f - smoothstep(std::max(0.0f, halfWidth - feather * 0.5f), halfWidth + feather * 0.5f, dist);
    }

    if (kind == LayerExtractionKind::Shadows) {
        // 暗部与墨线轮廓（对标 PS 色彩范围「阴影」）
        const float cutoff = 0.16f + 0.40f * sens01;
        const float feather = 0.04f + 0.24f * soft01;
        return 1.0f - smoothstep(std::max(0.0f, cutoff - feather * 0.5f), cutoff + feather * 0.5f, luma);
    }

    if (kind == LayerExtractionKind::Highlights) {
        // 亮部与高光（对标 PS 色彩范围「高光」）
        const float cutoff = 0.86f - 0.38f * sens01;
        const float feather = 0.04f + 0.24f * soft01;
        return smoothstep(std::max(0.0f, cutoff - feather * 0.5f), std::min(1.0f, cutoff + feather * 0.5f), luma);
    }

    float hDeg = 0.0f;
    float sat = 0.0f;
    float val = 0.0f;
    rgbToHsvDeg(r, g, b, hDeg, sat, val);

    if (kind == LayerExtractionKind::White) {
        // 铅白 / 蛤粉 / 珍珠高光：高明度 + 低饱和度
        const float lumaTh = 0.86f - 0.32f * sens01;
        const float satMax = 0.10f + 0.26f * sens01;
        const float lumaFea = 0.04f + 0.16f * soft01;
        const float satFea = 0.04f + 0.14f * soft01;
        const float wL = smoothstep(std::max(0.0f, lumaTh - lumaFea * 0.5f), std::min(1.0f, lumaTh + lumaFea * 0.5f), luma);
        const float wS = 1.0f - smoothstep(std::max(0.0f, satMax - satFea * 0.5f), satMax + satFea * 0.5f, sat);
        return wL * wS;
    }

    // 7 大彩色颜料通道软权重分色
    const HueBandSpec spec = hueBandForColorKind(kind);
    const float expand = (sens01 - 0.5f) * 18.0f; // 灵敏度调节色相容差宽度
    const float hStart = spec.hStart - expand;
    const float hEnd = spec.hEnd + expand;
    const float hueFeather = 6.0f + 20.0f * soft01;
    const float dist = hueDistanceToBand(hDeg, hStart, hEnd);
    const float wHue = 1.0f - smoothstep(0.0f, hueFeather, dist);
    if (wHue <= 1e-4f) {
        return 0.0f;
    }

    const float satMin = std::max(0.03f, spec.minSatBase + (0.5f - sens01) * 0.12f);
    const float satFeather = 0.04f + 0.08f * soft01;
    const float wSat = smoothstep(std::max(0.0f, satMin - satFeather * 0.5f), satMin + satFeather * 0.8f, sat);

    const float valMin = std::max(0.03f, spec.minValBase + (0.5f - sens01) * 0.05f);
    const float wVal = smoothstep(valMin * 0.5f, valMin * 1.6f, val);

    // 抑制极亮纯白杂散渗入色相层
    const float whiteGuard = 1.0f - smoothstep(0.90f, 0.99f, luma) * (1.0f - smoothstep(0.04f, 0.18f, sat));
    return wHue * wSat * wVal * whiteGuard;
}

// 明确封装 cv::Mat 逐像素最大值，避免 OpenCV MatExpr 触发 std::max ADL 冲突
cv::Mat matMax(const cv::Mat& a, const cv::Mat& b)
{
    cv::Mat out;
    cv::max(a, b, out);
    return out;
}

cv::Mat matMaxScalar(const cv::Mat& a, double scalar)
{
    cv::Mat out;
    cv::max(a, scalar, out);
    return out;
}

// 稳健百分位 / MAD 归一化工具，将任意浮点响应图平滑映射为 [0, 1] 概率蒙版
cv::Mat robustThresholdMask(
    const cv::Mat& response32f,
    const cv::Mat& validAlphaMask,
    float sens01,
    float soft01,
    float baseZSigma = 2.2f,
    float minAbsFloor = 0.03f)
{
    CV_Assert(response32f.type() == CV_32FC1);
    const int rows = response32f.rows;
    const int cols = response32f.cols;

    std::vector<float> samples;
    const int step = std::max(1, static_cast<int>(std::sqrt(static_cast<double>(rows) * cols / 65536.0)));
    samples.reserve(static_cast<std::size_t>((rows / step + 1) * (cols / step + 1)));

    for (int y = 0; y < rows; y += step) {
        const float* rPtr = response32f.ptr<float>(y);
        const std::uint8_t* aPtr = validAlphaMask.empty() ? nullptr : validAlphaMask.ptr<std::uint8_t>(y);
        for (int x = 0; x < cols; x += step) {
            if (aPtr && aPtr[x] < 16) {
                continue;
            }
            const float v = rPtr[x];
            if (std::isfinite(v) && v >= 0.0f) {
                samples.push_back(v);
            }
        }
    }

    if (samples.empty()) {
        return cv::Mat::zeros(rows, cols, CV_32FC1);
    }

    const std::size_t mid = samples.size() / 2;
    std::nth_element(samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(mid), samples.end());
    const float median = samples[mid];

    std::vector<float> absDevs(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        absDevs[i] = std::fabs(samples[i] - median);
    }
    std::nth_element(absDevs.begin(), absDevs.begin() + static_cast<std::ptrdiff_t>(mid), absDevs.end());
    const float mad = std::max(absDevs[mid] * 1.4826f, 1e-4f);

    // sens01 越高，阈值越低，提取更灵敏
    const float zMult = std::max(0.35f, baseZSigma * (1.55f - 1.15f * sens01));
    const float th = std::max(minAbsFloor * (1.35f - 0.70f * sens01), median + zMult * mad);
    const float span = std::max(0.02f, mad * (0.9f + 2.4f * soft01) + th * (0.25f + 0.45f * soft01));
    const float lo = std::max(0.0f, th - span * 0.35f);
    const float hi = th + span * 0.65f;

    cv::Mat out(rows, cols, CV_32FC1);
    for (int y = 0; y < rows; ++y) {
        const float* rPtr = response32f.ptr<float>(y);
        const std::uint8_t* aPtr = validAlphaMask.empty() ? nullptr : validAlphaMask.ptr<std::uint8_t>(y);
        float* oPtr = out.ptr<float>(y);
        for (int x = 0; x < cols; ++x) {
            if (aPtr && aPtr[x] < 16) {
                oPtr[x] = 0.0f;
            } else {
                oPtr[x] = smoothstep(lo, hi, rPtr[x]);
            }
        }
    }
    return out;
}

cv::Mat buildCrackResponse(const cv::Mat& gray32f, float sens01)
{
    // 多方向细长线状形态学顶帽/黑帽 + 各向异性差分（压制普通块面与圆点，凸显断裂裂隙）
    const int kLen = 11;
    std::array<cv::Mat, 4> kernels;
    kernels[0] = cv::Mat::zeros(1, kLen, CV_8UC1);
    kernels[0].setTo(1);
    kernels[1] = cv::Mat::zeros(kLen, 1, CV_8UC1);
    kernels[1].setTo(1);
    kernels[2] = cv::Mat::eye(kLen, kLen, CV_8UC1);
    kernels[3] = cv::Mat::zeros(kLen, kLen, CV_8UC1);
    for (int i = 0; i < kLen; ++i) {
        kernels[3].at<std::uint8_t>(i, kLen - 1 - i) = 1;
    }

    cv::Mat smooth;
    cv::GaussianBlur(gray32f, smooth, cv::Size(3, 3), 0.7);

    cv::Mat maxOpen(gray32f.size(), CV_32FC1, cv::Scalar(0.0f));
    cv::Mat minOpen(gray32f.size(), CV_32FC1, cv::Scalar(1.0f));
    cv::Mat maxClose(gray32f.size(), CV_32FC1, cv::Scalar(0.0f));
    cv::Mat minClose(gray32f.size(), CV_32FC1, cv::Scalar(1.0f));

    cv::Mat tmp;
    for (const auto& k : kernels) {
        cv::morphologyEx(smooth, tmp, cv::MORPH_OPEN, k);
        cv::max(maxOpen, tmp, maxOpen);
        cv::min(minOpen, tmp, minOpen);

        cv::morphologyEx(smooth, tmp, cv::MORPH_CLOSE, k);
        cv::max(maxClose, tmp, maxClose);
        cv::min(minClose, tmp, minClose);
    }

    // 亮裂隙：沿裂隙方向开运算保留，垂直方向开运算滤除 -> maxOpen - minOpen；
    // 暗裂隙：沿裂隙方向闭运算保留，垂直方向闭运算填平 -> maxClose - minClose
    cv::Mat brightLinear = matMaxScalar(maxOpen - minOpen, 0.0);
    cv::Mat darkLinear = matMaxScalar(maxClose - minClose, 0.0);

    // 额外叠加正交细线黑帽/顶帽增强极细微裂痕
    cv::Mat response = matMax(brightLinear * 1.15f, darkLinear * 0.95f);

    // 抑制极小孤立噪点，保留细长连通裂纹特征
    cv::Mat bin;
    const double peak = 0.04 + (1.0 - sens01) * 0.04;
    cv::threshold(response, bin, peak, 255, cv::THRESH_BINARY);
    bin.convertTo(bin, CV_8UC1);

    cv::Mat labels, stats, centroids;
    const int nComp = cv::connectedComponentsWithStats(bin, labels, stats, centroids, 8, CV_32S);
    cv::Mat keepMask = cv::Mat::zeros(bin.size(), CV_8UC1);
    for (int i = 1; i < nComp; ++i) {
        const int area = stats.at<int>(i, cv::CC_STAT_AREA);
        const int bw = stats.at<int>(i, cv::CC_STAT_WIDTH);
        const int bh = stats.at<int>(i, cv::CC_STAT_HEIGHT);
        const int maxDim = std::max(bw, bh);
        const int minDim = std::max(1, std::min(bw, bh));
        const float aspect = static_cast<float>(maxDim) / static_cast<float>(minDim);
        const float fillRatio = static_cast<float>(area) / static_cast<float>(std::max(1, bw * bh));
        if (maxDim >= 8 && (aspect >= 2.2f || fillRatio <= 0.45f)) {
            keepMask.setTo(255, labels == i);
        }
    }

    cv::Mat keepFloat;
    cv::GaussianBlur(keepMask, keepMask, cv::Size(5, 5), 1.4);
    keepMask.convertTo(keepFloat, CV_32FC1, 1.0 / 255.0);
    return response.mul(0.25f + 0.75f * keepFloat);
}

cv::Mat buildCreaseResponse(const cv::Mat& gray32f)
{
    // 装裱折皱多表现为横/纵向长条带状明暗压痕：用长条方向均值与法向宽模糊作差凸显折痕
    const int longLen = std::clamp((std::min(gray32f.cols, gray32f.rows) / 14) | 1, 21, 51);
    const int crossLen = 15;

    cv::Mat hAlong, hCross;
    cv::blur(gray32f, hAlong, cv::Size(longLen, 3));
    cv::blur(gray32f, hCross, cv::Size(longLen, crossLen));
    cv::Mat hCrease = cv::abs(hAlong - hCross);

    cv::Mat vAlong, vCross;
    cv::blur(gray32f, vAlong, cv::Size(3, longLen));
    cv::blur(gray32f, vCross, cv::Size(crossLen, longLen));
    cv::Mat vCrease = cv::abs(vAlong - vCross);

    cv::Mat response = matMax(hCrease, vCrease);
    cv::GaussianBlur(response, response, cv::Size(5, 5), 1.2);
    return response;
}

cv::Mat buildMissingResponse(const cv::Mat& rgb32f, const cv::Mat& gray32f)
{
    // 缺失/颜料剥落：局部显著偏亮 + 饱和度骤降 + 内部纹理偏平滑（露出浅色纸底/托纸）
    cv::Mat hsv;
    cv::cvtColor(rgb32f, hsv, cv::COLOR_RGB2HSV);
    std::vector<cv::Mat> ch;
    cv::split(hsv, ch);
    const cv::Mat& sat = ch[1];

    const int bgK = std::clamp((std::min(rgb32f.cols, rgb32f.rows) / 16) | 1, 25, 65);
    cv::Mat localLumaBg, localSatBg;
    cv::GaussianBlur(gray32f, localLumaBg, cv::Size(bgK, bgK), bgK * 0.28);
    cv::GaussianBlur(sat, localSatBg, cv::Size(bgK, bgK), bgK * 0.28);

    // 局部纹理方差（剥落露底区域内部通常较均匀）
    cv::Mat meanG, sqMeanG;
    cv::blur(gray32f, meanG, cv::Size(7, 7));
    cv::blur(gray32f.mul(gray32f), sqMeanG, cv::Size(7, 7));
    cv::Mat localStd;
    cv::sqrt(matMaxScalar(sqMeanG - meanG.mul(meanG), 0.0), localStd);

    cv::Mat brightJump = matMaxScalar(gray32f - localLumaBg, 0.0);
    cv::Mat satDrop = matMaxScalar(localSatBg - sat, 0.0);
    cv::Mat lowSatWeight = matMaxScalar(1.0f - sat * 2.2f, 0.0);
    cv::Mat smoothBonus = matMaxScalar(1.0f - localStd * 3.5f, 0.25);

    cv::Mat response = (brightJump * 1.15f + satDrop * 0.70f).mul(0.35f + 0.65f * lowSatWeight).mul(smoothBonus);
    cv::GaussianBlur(response, response, cv::Size(5, 5), 1.0);
    return response;
}

cv::Mat buildStainResponse(const cv::Mat& rgb8, const cv::Mat& gray32f)
{
    // 污迹/水渍/黄斑：中大尺度局部偏暗或异常泛黄褐，同时屏蔽锐利墨线边缘
    cv::Mat lab8;
    cv::cvtColor(rgb8, lab8, cv::COLOR_RGB2Lab);
    cv::Mat lab32f;
    lab8.convertTo(lab32f, CV_32FC3, 1.0 / 255.0);
    std::vector<cv::Mat> labCh;
    cv::split(lab32f, labCh);
    const cv::Mat& L = labCh[0];
    const cv::Mat& a = labCh[1];
    const cv::Mat& b = labCh[2];

    const int globalK = std::clamp((std::min(rgb8.cols, rgb8.rows) / 7) | 1, 51, 151);
    const int localK = std::clamp((std::min(rgb8.cols, rgb8.rows) / 36) | 1, 11, 29);

    cv::Mat lLocal, lGlobal, aLocal, aGlobal, bLocal, bGlobal;
    cv::GaussianBlur(L, lLocal, cv::Size(localK, localK), localK * 0.25);
    cv::GaussianBlur(L, lGlobal, cv::Size(globalK, globalK), globalK * 0.28);
    cv::GaussianBlur(a, aLocal, cv::Size(localK, localK), localK * 0.25);
    cv::GaussianBlur(a, aGlobal, cv::Size(globalK, globalK), globalK * 0.28);
    cv::GaussianBlur(b, bLocal, cv::Size(localK, localK), localK * 0.25);
    cv::GaussianBlur(b, bGlobal, cv::Size(globalK, globalK), globalK * 0.28);

    // 排除高频墨线/细纹，聚焦斑块状水渍/污斑
    cv::Mat gx, gy, gradMag;
    cv::Sobel(gray32f, gx, CV_32F, 1, 0, 3);
    cv::Sobel(gray32f, gy, CV_32F, 0, 1, 3);
    cv::magnitude(gx, gy, gradMag);
    cv::GaussianBlur(gradMag, gradMag, cv::Size(7, 7), 1.5);
    cv::Mat flatWeight = matMaxScalar(1.0f - gradMag * 2.5f, 0.15);

    cv::Mat darken = matMaxScalar(lGlobal - lLocal, 0.0);
    cv::Mat yellowBrown = matMaxScalar(bLocal - bGlobal, 0.0) * 0.9f + matMaxScalar(aLocal - aGlobal, 0.0) * 0.7f;
    return (darken * 1.1f + yellowBrown * 1.3f).mul(flatWeight);
}

cv::Mat buildBiologicalResponse(const cv::Mat& gray32f, float sens01)
{
    // 生物病害（虫蛀孔洞 / 霉斑 / 狐斑）：小至中等尺度的孤立紧凑暗斑或亮洞
    cv::Mat kSmall = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(9, 9));
    cv::Mat kMed = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(19, 19));

    cv::Mat bh1, bh2, th1;
    cv::morphologyEx(gray32f, bh1, cv::MORPH_BLACKHAT, kSmall);
    cv::morphologyEx(gray32f, bh2, cv::MORPH_BLACKHAT, kMed);
    cv::morphologyEx(gray32f, th1, cv::MORPH_TOPHAT, kSmall);

    cv::Mat spotResp = matMax(matMax(bh1, bh2 * 0.85f), th1 * 0.9f);

    // 通过连通域尺寸与紧凑度筛选孤立斑点/虫洞，排除细长线条与大片色块
    cv::Mat bin;
    const double th = 0.055 + (1.0 - sens01) * 0.055;
    cv::threshold(spotResp, bin, th, 255, cv::THRESH_BINARY);
    bin.convertTo(bin, CV_8UC1);

    cv::Mat labels, stats, centroids;
    const int nComp = cv::connectedComponentsWithStats(bin, labels, stats, centroids, 8, CV_32S);
    const int maxSpotArea = std::max(80, static_cast<int>(gray32f.rows * gray32f.cols * 0.008));
    cv::Mat spotKeep = cv::Mat::zeros(bin.size(), CV_8UC1);

    for (int i = 1; i < nComp; ++i) {
        const int area = stats.at<int>(i, cv::CC_STAT_AREA);
        const int bw = stats.at<int>(i, cv::CC_STAT_WIDTH);
        const int bh = stats.at<int>(i, cv::CC_STAT_HEIGHT);
        const float aspect = static_cast<float>(std::max(bw, bh)) / static_cast<float>(std::max(1, std::min(bw, bh)));
        if (area >= 6 && area <= maxSpotArea && aspect <= 3.6f) {
            spotKeep.setTo(255, labels == i);
        }
    }

    cv::Mat keepFloat;
    cv::GaussianBlur(spotKeep, spotKeep, cv::Size(5, 5), 1.3);
    spotKeep.convertTo(keepFloat, CV_32FC1, 1.0 / 255.0);
    return spotResp.mul(0.15f + 0.85f * keepFloat);
}

cv::Mat buildSubjectMask(
    const cv::Mat& rgb8,
    const cv::Mat& validAlphaMask,
    float sens01,
    float soft01)
{
    const int origW = rgb8.cols;
    const int origH = rgb8.rows;
    const int maxDim = std::max(origW, origH);
    const double scale = (maxDim > 420) ? (420.0 / static_cast<double>(maxDim)) : 1.0;
    const int workW = std::max(16, static_cast<int>(std::lround(origW * scale)));
    const int workH = std::max(16, static_cast<int>(std::lround(origH * scale)));

    cv::Mat smallRgb;
    if (workW != origW || workH != origH) {
        cv::resize(rgb8, smallRgb, cv::Size(workW, workH), 0, 0, cv::INTER_AREA);
    } else {
        smallRgb = rgb8;
    }

    cv::Mat smallLab;
    cv::cvtColor(smallRgb, smallLab, cv::COLOR_RGB2Lab);
    cv::Mat smallLabF;
    smallLab.convertTo(smallLabF, CV_32FC3);

    // 1. 采样外围边框估计绢/纸底色均值（古画主体通常位于画面中腹，边缘多为底绢/装裱背景）
    const int borderX = std::max(2, workW / 12);
    const int borderY = std::max(2, workH / 12);
    cv::Vec3d bgSum(0.0, 0.0, 0.0);
    std::uint64_t bgCount = 0;
    for (int y = 0; y < workH; ++y) {
        const cv::Vec3f* row = smallLabF.ptr<cv::Vec3f>(y);
        for (int x = 0; x < workW; ++x) {
            if (x < borderX || x >= workW - borderX || y < borderY || y >= workH - borderY) {
                bgSum += cv::Vec3d(row[x][0], row[x][1], row[x][2]);
                ++bgCount;
            }
        }
    }
    const cv::Vec3f bgMean = (bgCount > 0)
        ? cv::Vec3f(
              static_cast<float>(bgSum[0] / bgCount),
              static_cast<float>(bgSum[1] / bgCount),
              static_cast<float>(bgSum[2] / bgCount))
        : cv::Vec3f(128.0f, 128.0f, 128.0f);

    // 2. 结合 Lab 边框对比度 + 局部细节纹理 + 柔和中心先验生成 GrabCut 初始 Trimap
    cv::Mat smallGray, gx, gy, detailMag;
    cv::cvtColor(smallRgb, smallGray, cv::COLOR_RGB2GRAY);
    smallGray.convertTo(smallGray, CV_32FC1, 1.0 / 255.0);
    cv::Sobel(smallGray, gx, CV_32F, 1, 0, 3);
    cv::Sobel(smallGray, gy, CV_32F, 0, 1, 3);
    cv::magnitude(gx, gy, detailMag);
    cv::GaussianBlur(detailMag, detailMag, cv::Size(11, 11), 3.0);

    cv::Mat saliency(workH, workW, CV_32FC1);
    float maxSal = 1e-4f;
    for (int y = 0; y < workH; ++y) {
        const cv::Vec3f* labRow = smallLabF.ptr<cv::Vec3f>(y);
        const float* detRow = detailMag.ptr<float>(y);
        float* sRow = saliency.ptr<float>(y);
        const float ny = (static_cast<float>(y) + 0.5f) / static_cast<float>(workH) * 2.0f - 1.0f;
        for (int x = 0; x < workW; ++x) {
            const float nx = (static_cast<float>(x) + 0.5f) / static_cast<float>(workW) * 2.0f - 1.0f;
            const float dL = labRow[x][0] - bgMean[0];
            const float dA = labRow[x][1] - bgMean[1];
            const float dB = labRow[x][2] - bgMean[2];
            const float colorDist = std::sqrt(dL * dL * 0.7f + dA * dA * 1.4f + dB * dB * 1.4f) / 100.0f;
            const float centerPrior = std::exp(-(nx * nx + ny * ny) * 0.75f);
            const float score = (colorDist * 0.70f + detRow[x] * 1.25f) * (0.45f + 0.55f * centerPrior);
            sRow[x] = score;
            if (score > maxSal) {
                maxSal = score;
            }
        }
    }
    saliency /= maxSal;

    cv::Mat gcMask(workH, workW, CV_8UC1, cv::Scalar(cv::GC_PR_BGD));
    const float fgTh = std::clamp(0.62f - 0.28f * sens01, 0.22f, 0.78f);
    const float prFgTh = std::clamp(0.36f - 0.18f * sens01, 0.12f, 0.55f);
    const float bgTh = std::clamp(0.14f - 0.06f * sens01, 0.04f, 0.24f);

    int fgCount = 0;
    int bgSeedCount = 0;
    for (int y = 0; y < workH; ++y) {
        const float* sRow = saliency.ptr<float>(y);
        std::uint8_t* mRow = gcMask.ptr<std::uint8_t>(y);
        const bool isOuterEdge = (y < std::max(2, borderY / 2) || y >= workH - std::max(2, borderY / 2));
        for (int x = 0; x < workW; ++x) {
            const bool isBorder = isOuterEdge || (x < std::max(2, borderX / 2) || x >= workW - std::max(2, borderX / 2));
            const float s = sRow[x];
            if (isBorder && s < prFgTh) {
                mRow[x] = cv::GC_BGD;
                ++bgSeedCount;
            } else if (s >= fgTh) {
                mRow[x] = cv::GC_FGD;
                ++fgCount;
            } else if (s >= prFgTh) {
                mRow[x] = cv::GC_PR_FGD;
                ++fgCount;
            } else if (s <= bgTh) {
                mRow[x] = cv::GC_BGD;
                ++bgSeedCount;
            } else {
                mRow[x] = cv::GC_PR_BGD;
            }
        }
    }

    cv::Mat maskFloat(workH, workW, CV_32FC1, cv::Scalar(0.0f));
    if (fgCount >= 16 && bgSeedCount >= 16) {
        cv::Mat bgr;
        cv::cvtColor(smallRgb, bgr, cv::COLOR_RGB2BGR);
        cv::Mat bgdModel, fgdModel;
        cv::grabCut(bgr, gcMask, cv::Rect(), bgdModel, fgdModel, 3, cv::GC_INIT_WITH_MASK);
        for (int y = 0; y < workH; ++y) {
            const std::uint8_t* mRow = gcMask.ptr<std::uint8_t>(y);
            float* oRow = maskFloat.ptr<float>(y);
            for (int x = 0; x < workW; ++x) {
                oRow[x] = (mRow[x] == cv::GC_FGD || mRow[x] == cv::GC_PR_FGD) ? 1.0f : 0.0f;
            }
        }
    } else {
        for (int y = 0; y < workH; ++y) {
            const float* sRow = saliency.ptr<float>(y);
            float* oRow = maskFloat.ptr<float>(y);
            for (int x = 0; x < workW; ++x) {
                oRow[x] = smoothstep(prFgTh * 0.7f, fgTh, sRow[x]);
            }
        }
    }

    // 边缘柔化并还原至分析尺寸
    const int featherK = std::max(3, (static_cast<int>(std::lround(3.0f + soft01 * 10.0f)) | 1));
    cv::GaussianBlur(maskFloat, maskFloat, cv::Size(featherK, featherK), featherK * 0.30);

    cv::Mat fullMask;
    if (workW != origW || workH != origH) {
        cv::resize(maskFloat, fullMask, cv::Size(origW, origH), 0, 0, cv::INTER_LINEAR);
    } else {
        fullMask = maskFloat;
    }

    if (!validAlphaMask.empty()) {
        for (int y = 0; y < origH; ++y) {
            const std::uint8_t* aRow = validAlphaMask.ptr<std::uint8_t>(y);
            float* mRow = fullMask.ptr<float>(y);
            for (int x = 0; x < origW; ++x) {
                if (aRow[x] < 16) {
                    mRow[x] = 0.0f;
                }
            }
        }
    }
    return fullMask;
}

// 空间/病害/主体类分析提取：在大图上限制分析金字塔 <= 2048px（毫秒~秒级、低内存），再按原分辨率回写分块
LayerExtractionResult extractSpatialKind(
    const core::PaintDevice& sourceDevice,
    const QSize& canvasSize,
    const LayerExtractionParams& params,
    const LayerExtractProgressFn& onProgress,
    const std::atomic<bool>* cancelFlag)
{
    LayerExtractionResult result;
    result.kind = params.kind;
    result.suggestedLayerName = layerExtractionLayerName(params.kind);

    auto isCancelled = [&]() {
        return cancelFlag && cancelFlag->load(std::memory_order_acquire);
    };
    auto report = [&](int pct, const QString& text) {
        if (onProgress) {
            onProgress(std::clamp(pct, 0, 100), text);
        }
    };

    const int w = canvasSize.width();
    const int h = canvasSize.height();
    const int maxEdge = std::max(w, h);
    constexpr int kMaxAnalysisEdge = 2048;
    const double scale = (maxEdge > kMaxAnalysisEdge)
        ? (static_cast<double>(kMaxAnalysisEdge) / static_cast<double>(maxEdge))
        : 1.0;
    const int anaW = std::max(1, static_cast<int>(std::lround(w * scale)));
    const int anaH = std::max(1, static_cast<int>(std::lround(h * scale)));

    report(8, QStringLiteral("正在准备 %1 分析图像...").arg(result.suggestedLayerName));

    // 生成直通 RGB8 与 Alpha8 分析图（大图走分块下采样，免除 1GB 整图分配）
    std::vector<std::uint8_t> premulBuf(static_cast<std::size_t>(anaW) * static_cast<std::size_t>(anaH) * 4U, 0);
    if (anaW == w && anaH == h) {
        sourceDevice.readRect(QRect(0, 0, w, h), premulBuf.data(), anaW * 4);
    } else {
        sourceDevice.renderThumbnailRgba8(QRect(0, 0, w, h), anaW, anaH, premulBuf.data(), anaW * 4);
    }

    if (isCancelled()) {
        result.cancelled = true;
        return result;
    }

    cv::Mat rgb8(anaH, anaW, CV_8UC3);
    cv::Mat alpha8(anaH, anaW, CV_8UC1);
    for (int y = 0; y < anaH; ++y) {
        const std::uint8_t* src = premulBuf.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(anaW) * 4U;
        cv::Vec3b* dstRgb = rgb8.ptr<cv::Vec3b>(y);
        std::uint8_t* dstA = alpha8.ptr<std::uint8_t>(y);
        for (int x = 0; x < anaW; ++x) {
            const std::uint8_t a = src[x * 4 + 3];
            dstA[x] = a;
            if (a == 255) {
                dstRgb[x] = cv::Vec3b(src[x * 4 + 0], src[x * 4 + 1], src[x * 4 + 2]);
            } else if (a == 0) {
                dstRgb[x] = cv::Vec3b(0, 0, 0);
            } else {
                const auto unp = [a](std::uint8_t c) noexcept {
                    return static_cast<std::uint8_t>(std::min<int>(255, (static_cast<int>(c) * 255 + (a >> 1)) / a));
                };
                dstRgb[x] = cv::Vec3b(unp(src[x * 4 + 0]), unp(src[x * 4 + 1]), unp(src[x * 4 + 2]));
            }
        }
    }

    cv::Mat rgb32f;
    rgb8.convertTo(rgb32f, CV_32FC3, 1.0 / 255.0);
    cv::Mat gray32f;
    cv::cvtColor(rgb32f, gray32f, cv::COLOR_RGB2GRAY);

    const float sens01 = std::clamp(static_cast<float>(params.sensitivity) / 100.0f, 0.0f, 1.0f);
    const float soft01 = std::clamp(static_cast<float>(params.softness) / 100.0f, 0.0f, 1.0f);

    report(28, QStringLiteral("正在计算「%1」特征蒙版...").arg(result.suggestedLayerName));

    cv::Mat mask32f;
    switch (params.kind) {
    case LayerExtractionKind::Cracks: {
        const cv::Mat resp = buildCrackResponse(gray32f, sens01);
        mask32f = robustThresholdMask(resp, alpha8, sens01, soft01, 2.3f, 0.035f);
        break;
    }
    case LayerExtractionKind::Creases: {
        const cv::Mat resp = buildCreaseResponse(gray32f);
        mask32f = robustThresholdMask(resp, alpha8, sens01, soft01, 2.2f, 0.030f);
        break;
    }
    case LayerExtractionKind::Missing: {
        const cv::Mat resp = buildMissingResponse(rgb32f, gray32f);
        mask32f = robustThresholdMask(resp, alpha8, sens01, soft01, 2.1f, 0.040f);
        break;
    }
    case LayerExtractionKind::Stains: {
        const cv::Mat resp = buildStainResponse(rgb8, gray32f);
        mask32f = robustThresholdMask(resp, alpha8, sens01, soft01, 2.0f, 0.030f);
        break;
    }
    case LayerExtractionKind::Biological: {
        const cv::Mat resp = buildBiologicalResponse(gray32f, sens01);
        mask32f = robustThresholdMask(resp, alpha8, sens01, soft01, 2.4f, 0.040f);
        break;
    }
    case LayerExtractionKind::Damage: {
        const cv::Mat mMiss = robustThresholdMask(buildMissingResponse(rgb32f, gray32f), alpha8, sens01, soft01, 2.2f, 0.040f);
        const cv::Mat mCrk = robustThresholdMask(buildCrackResponse(gray32f, sens01), alpha8, sens01, soft01, 2.4f, 0.035f);
        const cv::Mat mBio = robustThresholdMask(buildBiologicalResponse(gray32f, sens01), alpha8, sens01, soft01, 2.5f, 0.040f);
        mask32f = matMax(matMax(mMiss, mCrk * 0.95f), mBio * 0.90f);
        break;
    }
    case LayerExtractionKind::Subject: {
        mask32f = buildSubjectMask(rgb8, alpha8, sens01, soft01);
        break;
    }
    default:
        mask32f = cv::Mat::zeros(anaH, anaW, CV_32FC1);
        break;
    }

    if (isCancelled()) {
        result.cancelled = true;
        return result;
    }

    // 柔和羽化平滑，避免二值锯齿
    if (soft01 > 0.02f && params.kind != LayerExtractionKind::Subject) {
        const int fk = std::max(3, (static_cast<int>(std::lround(1.0f + soft01 * 6.0f)) | 1));
        cv::GaussianBlur(mask32f, mask32f, cv::Size(fk, fk), fk * 0.28);
    }

    report(65, QStringLiteral("正在按全分辨率回写「%1」分块像素...").arg(result.suggestedLayerName));

    // 多线程将全分辨率原图像素与蒙版乘合写入稀疏 PaintDevice（透明空块零分配）
    std::vector<std::pair<core::TileCoord, std::shared_ptr<const core::Tile>>> srcTiles;
    srcTiles.reserve(sourceDevice.allocatedTileCount());
    sourceDevice.forEachTile([&](core::TileCoord coord, const std::shared_ptr<core::Tile>& tile) {
        const QRect tr(coord.x * core::kTileSize, coord.y * core::kTileSize, core::kTileSize, core::kTileSize);
        if (tr.intersects(QRect(0, 0, w, h))) {
            srcTiles.emplace_back(coord, tile);
        }
    });

    auto outDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    if (srcTiles.empty()) {
        result.ok = true;
        result.empty = true;
        result.extractedDevice = std::move(outDevice);
        return result;
    }

    struct WorkerOut {
        std::vector<std::pair<core::TileCoord, std::shared_ptr<core::Tile>>> tiles;
        std::uint64_t hitPixels = 0;
        std::uint64_t validPixels = 0;
    };

    const unsigned int hw = std::max(1U, std::thread::hardware_concurrency());
    const std::size_t workerCount = (srcTiles.size() >= 16 && hw > 1)
        ? std::min<std::size_t>(hw, srcTiles.size() / 4)
        : 1U;
    std::vector<WorkerOut> workerOutputs(workerCount);

    const float sx = static_cast<float>(anaW) / static_cast<float>(w);
    const float sy = static_cast<float>(anaH) / static_cast<float>(h);

    auto sampleMaskBilinear = [&](int gx, int gy) noexcept -> float {
        if (anaW == w && anaH == h) {
            return mask32f.at<float>(gy, gx);
        }
        const float fx = std::clamp((static_cast<float>(gx) + 0.5f) * sx - 0.5f, 0.0f, static_cast<float>(anaW - 1));
        const float fy = std::clamp((static_cast<float>(gy) + 0.5f) * sy - 0.5f, 0.0f, static_cast<float>(anaH - 1));
        const int x0 = static_cast<int>(fx);
        const int y0 = static_cast<int>(fy);
        const int x1 = std::min(anaW - 1, x0 + 1);
        const int y1 = std::min(anaH - 1, y0 + 1);
        const float dx = fx - static_cast<float>(x0);
        const float dy = fy - static_cast<float>(y0);
        const float* r0 = mask32f.ptr<float>(y0);
        const float* r1 = mask32f.ptr<float>(y1);
        const float v0 = r0[x0] * (1.0f - dx) + r0[x1] * dx;
        const float v1 = r1[x0] * (1.0f - dx) + r1[x1] * dx;
        return v0 * (1.0f - dy) + v1 * dy;
    };

    auto processRange = [&](std::size_t wIdx, std::size_t beginIdx, std::size_t endIdx) {
        WorkerOut& wo = workerOutputs[wIdx];
        std::uint8_t tileBuf[core::kTilePixelCount * 4];
        for (std::size_t i = beginIdx; i < endIdx; ++i) {
            if (isCancelled()) {
                return;
            }
            const core::TileCoord coord = srcTiles[i].first;
            const std::uint8_t* srcData = srcTiles[i].second->data();
            const int baseX = coord.x * core::kTileSize;
            const int baseY = coord.y * core::kTileSize;

            bool anyNonZero = false;
            bool allOpaque = true;
            std::memset(tileBuf, 0, sizeof(tileBuf));

            for (int ly = 0; ly < core::kTileSize; ++ly) {
                const int gy = baseY + ly;
                if (gy < 0 || gy >= h) {
                    allOpaque = false;
                    continue;
                }
                const std::uint8_t* sRow = srcData + static_cast<std::size_t>(ly) * core::kTileSize * 4U;
                std::uint8_t* dRow = tileBuf + static_cast<std::size_t>(ly) * core::kTileSize * 4U;
                for (int lx = 0; lx < core::kTileSize; ++lx) {
                    const int gx = baseX + lx;
                    if (gx < 0 || gx >= w) {
                        allOpaque = false;
                        continue;
                    }
                    const std::uint8_t* sp = sRow + static_cast<std::size_t>(lx) * 4U;
                    const std::uint8_t srcA = sp[3];
                    if (srcA == 0) {
                        allOpaque = false;
                        continue;
                    }
                    ++wo.validPixels;
                    const float m = clamp01(sampleMaskBilinear(gx, gy));
                    const int newA = static_cast<int>(std::lround(static_cast<float>(srcA) * m));
                    if (newA <= 1) {
                        allOpaque = false;
                        continue;
                    }
                    std::uint8_t* dp = dRow + static_cast<std::size_t>(lx) * 4U;
                    if (newA == srcA) {
                        dp[0] = sp[0];
                        dp[1] = sp[1];
                        dp[2] = sp[2];
                        dp[3] = srcA;
                    } else {
                        // sp 已是预乘 RGBA8Premul，乘以权重 m 保持精确预乘关系且保留原始直通色彩
                        dp[0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sp[0] * m)), 0, newA));
                        dp[1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sp[1] * m)), 0, newA));
                        dp[2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sp[2] * m)), 0, newA));
                        dp[3] = static_cast<std::uint8_t>(newA);
                    }
                    anyNonZero = true;
                    ++wo.hitPixels;
                    if (newA < 255) {
                        allOpaque = false;
                    }
                }
            }

            if (anyNonZero) {
                auto tile = std::make_shared<core::Tile>(core::PixelFormat::Rgba8Premul, false);
                std::memcpy(tile->data(), tileBuf, sizeof(tileBuf));
                tile->setFullyOpaque(allOpaque);
                wo.tiles.emplace_back(coord, std::move(tile));
            }
        }
    };

    if (workerCount > 1) {
        std::vector<std::thread> threads;
        threads.reserve(workerCount);
        const std::size_t chunk = (srcTiles.size() + workerCount - 1) / workerCount;
        for (std::size_t wi = 0; wi < workerCount; ++wi) {
            const std::size_t b = wi * chunk;
            const std::size_t e = std::min(srcTiles.size(), b + chunk);
            if (b < e) {
                threads.emplace_back(processRange, wi, b, e);
            }
        }
        for (auto& t : threads) {
            t.join();
        }
    } else {
        processRange(0, 0, srcTiles.size());
    }

    if (isCancelled()) {
        result.cancelled = true;
        return result;
    }

    std::size_t totalOutTiles = 0;
    std::uint64_t totalHit = 0;
    std::uint64_t totalValid = 0;
    for (const auto& wo : workerOutputs) {
        totalOutTiles += wo.tiles.size();
        totalHit += wo.hitPixels;
        totalValid += wo.validPixels;
    }

    outDevice->reserveTiles(totalOutTiles);
    for (auto& wo : workerOutputs) {
        for (auto& kv : wo.tiles) {
            outDevice->setTile(kv.first, std::move(kv.second));
        }
    }

    result.ok = true;
    result.empty = (totalOutTiles == 0);
    result.coveragePercent = (totalValid > 0)
        ? (static_cast<double>(totalHit) * 100.0 / static_cast<double>(totalValid))
        : 0.0;
    result.extractedDevice = std::move(outDevice);
    report(100, QStringLiteral("提取完成"));
    return result;
}

} // namespace

QString layerExtractionButtonLabel(LayerExtractionKind kind)
{
    switch (kind) {
    case LayerExtractionKind::Grayscale:
        return QStringLiteral("提取灰度");
    case LayerExtractionKind::Shadows:
        return QStringLiteral("提取暗部");
    case LayerExtractionKind::Highlights:
        return QStringLiteral("提取高光");
    case LayerExtractionKind::Red:
        return QStringLiteral("提取红色");
    case LayerExtractionKind::Orange:
        return QStringLiteral("提取橙色");
    case LayerExtractionKind::Yellow:
        return QStringLiteral("提取黄色");
    case LayerExtractionKind::Green:
        return QStringLiteral("提取绿色");
    case LayerExtractionKind::Cyan:
        return QStringLiteral("提取青色");
    case LayerExtractionKind::Blue:
        return QStringLiteral("提取蓝色");
    case LayerExtractionKind::Purple:
        return QStringLiteral("提取紫色");
    case LayerExtractionKind::White:
        return QStringLiteral("提取白色");
    case LayerExtractionKind::Creases:
        return QStringLiteral("提取折皱");
    case LayerExtractionKind::Missing:
        return QStringLiteral("提取缺失");
    case LayerExtractionKind::Cracks:
        return QStringLiteral("提取断裂");
    case LayerExtractionKind::Stains:
        return QStringLiteral("提取污迹");
    case LayerExtractionKind::Damage:
        return QStringLiteral("提取残损");
    case LayerExtractionKind::Subject:
        return QStringLiteral("提取主体");
    case LayerExtractionKind::Biological:
        return QStringLiteral("提取生物病害");
    }
    return QStringLiteral("分层提取");
}

QString layerExtractionLayerName(LayerExtractionKind kind)
{
    switch (kind) {
    case LayerExtractionKind::Grayscale:
        return QStringLiteral("灰度提取");
    case LayerExtractionKind::Shadows:
        return QStringLiteral("暗部提取");
    case LayerExtractionKind::Highlights:
        return QStringLiteral("高光提取");
    case LayerExtractionKind::Red:
        return QStringLiteral("红色提取");
    case LayerExtractionKind::Orange:
        return QStringLiteral("橙色提取");
    case LayerExtractionKind::Yellow:
        return QStringLiteral("黄色提取");
    case LayerExtractionKind::Green:
        return QStringLiteral("绿色提取");
    case LayerExtractionKind::Cyan:
        return QStringLiteral("青色提取");
    case LayerExtractionKind::Blue:
        return QStringLiteral("蓝色提取");
    case LayerExtractionKind::Purple:
        return QStringLiteral("紫色提取");
    case LayerExtractionKind::White:
        return QStringLiteral("白色提取");
    case LayerExtractionKind::Creases:
        return QStringLiteral("折皱提取");
    case LayerExtractionKind::Missing:
        return QStringLiteral("缺失提取");
    case LayerExtractionKind::Cracks:
        return QStringLiteral("断裂提取");
    case LayerExtractionKind::Stains:
        return QStringLiteral("污迹提取");
    case LayerExtractionKind::Damage:
        return QStringLiteral("残损提取");
    case LayerExtractionKind::Subject:
        return QStringLiteral("主体提取");
    case LayerExtractionKind::Biological:
        return QStringLiteral("生物病害提取");
    }
    return QStringLiteral("分层提取");
}

bool isSpatialLayerExtraction(LayerExtractionKind kind) noexcept
{
    return static_cast<int>(kind) >= static_cast<int>(LayerExtractionKind::Creases);
}

LayerExtractionResult extractLayerFromPaintDevice(
    const core::PaintDevice& sourceDevice,
    const QSize& canvasSize,
    const LayerExtractionParams& params,
    const LayerExtractProgressFn& onProgress,
    const std::atomic<bool>* cancelFlag)
{
    LayerExtractionResult result;
    result.kind = params.kind;
    result.suggestedLayerName = layerExtractionLayerName(params.kind);

    if (!canvasSize.isValid() || canvasSize.isEmpty()) {
        result.errorMessage = QStringLiteral("画布尺寸无效。");
        return result;
    }

    if (isSpatialLayerExtraction(params.kind)) {
        return extractSpatialKind(sourceDevice, canvasSize, params, onProgress, cancelFlag);
    }

    auto isCancelled = [&]() {
        return cancelFlag && cancelFlag->load(std::memory_order_acquire);
    };
    auto report = [&](int pct, const QString& text) {
        if (onProgress) {
            onProgress(std::clamp(pct, 0, 100), text);
        }
    };

    report(5, QStringLiteral("正在多线程提取「%1」...").arg(result.suggestedLayerName));

    const int w = canvasSize.width();
    const int h = canvasSize.height();
    const QRect canvasRect(0, 0, w, h);

    std::vector<std::pair<core::TileCoord, std::shared_ptr<const core::Tile>>> srcTiles;
    srcTiles.reserve(sourceDevice.allocatedTileCount());
    sourceDevice.forEachTile([&](core::TileCoord coord, const std::shared_ptr<core::Tile>& tile) {
        const QRect tr(coord.x * core::kTileSize, coord.y * core::kTileSize, core::kTileSize, core::kTileSize);
        if (tr.intersects(canvasRect)) {
            srcTiles.emplace_back(coord, tile);
        }
    });

    auto outDevice = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    if (srcTiles.empty()) {
        result.ok = true;
        result.empty = true;
        result.extractedDevice = std::move(outDevice);
        report(100, QStringLiteral("提取完成"));
        return result;
    }

    const float sens01 = std::clamp(static_cast<float>(params.sensitivity) / 100.0f, 0.0f, 1.0f);
    const float soft01 = std::clamp(static_cast<float>(params.softness) / 100.0f, 0.0f, 1.0f);

    struct WorkerOut {
        std::vector<std::pair<core::TileCoord, std::shared_ptr<core::Tile>>> tiles;
        std::uint64_t hitPixels = 0;
        std::uint64_t validPixels = 0;
    };

    const unsigned int hw = std::max(1U, std::thread::hardware_concurrency());
    const std::size_t workerCount = (srcTiles.size() >= 16 && hw > 1)
        ? std::min<std::size_t>(hw, srcTiles.size() / 4)
        : 1U;
    std::vector<WorkerOut> workerOutputs(workerCount);
    std::atomic<std::size_t> doneTiles{0};

    auto processRange = [&](std::size_t wIdx, std::size_t beginIdx, std::size_t endIdx) {
        WorkerOut& wo = workerOutputs[wIdx];
        std::uint8_t tileBuf[core::kTilePixelCount * 4];
        constexpr float kInv255 = 1.0f / 255.0f;

        for (std::size_t i = beginIdx; i < endIdx; ++i) {
            if (isCancelled()) {
                return;
            }
            const core::TileCoord coord = srcTiles[i].first;
            const std::uint8_t* srcData = srcTiles[i].second->data();
            const int baseX = coord.x * core::kTileSize;
            const int baseY = coord.y * core::kTileSize;

            bool anyNonZero = false;
            bool allOpaque = true;
            std::memset(tileBuf, 0, sizeof(tileBuf));

            for (int ly = 0; ly < core::kTileSize; ++ly) {
                const int gy = baseY + ly;
                if (gy < 0 || gy >= h) {
                    allOpaque = false;
                    continue;
                }
                const std::uint8_t* sRow = srcData + static_cast<std::size_t>(ly) * core::kTileSize * 4U;
                std::uint8_t* dRow = tileBuf + static_cast<std::size_t>(ly) * core::kTileSize * 4U;
                for (int lx = 0; lx < core::kTileSize; ++lx) {
                    const int gx = baseX + lx;
                    if (gx < 0 || gx >= w) {
                        allOpaque = false;
                        continue;
                    }
                    const std::uint8_t* sp = sRow + static_cast<std::size_t>(lx) * 4U;
                    const std::uint8_t srcA = sp[3];
                    if (srcA == 0) {
                        allOpaque = false;
                        continue;
                    }
                    ++wo.validPixels;

                    float r = 0.0f;
                    float g = 0.0f;
                    float b = 0.0f;
                    if (srcA == 255) {
                        r = static_cast<float>(sp[0]) * kInv255;
                        g = static_cast<float>(sp[1]) * kInv255;
                        b = static_cast<float>(sp[2]) * kInv255;
                    } else {
                        const float invA = 1.0f / static_cast<float>(srcA);
                        r = std::min(1.0f, static_cast<float>(sp[0]) * invA);
                        g = std::min(1.0f, static_cast<float>(sp[1]) * invA);
                        b = std::min(1.0f, static_cast<float>(sp[2]) * invA);
                    }

                    const float m = evaluatePointMaskWeight(r, g, b, params.kind, sens01, soft01);
                    const int newA = static_cast<int>(std::lround(static_cast<float>(srcA) * m));
                    if (newA <= 1) {
                        allOpaque = false;
                        continue;
                    }

                    std::uint8_t* dp = dRow + static_cast<std::size_t>(lx) * 4U;
                    if (newA == srcA) {
                        dp[0] = sp[0];
                        dp[1] = sp[1];
                        dp[2] = sp[2];
                        dp[3] = srcA;
                    } else {
                        dp[0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sp[0] * m)), 0, newA));
                        dp[1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sp[1] * m)), 0, newA));
                        dp[2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sp[2] * m)), 0, newA));
                        dp[3] = static_cast<std::uint8_t>(newA);
                    }
                    anyNonZero = true;
                    ++wo.hitPixels;
                    if (newA < 255) {
                        allOpaque = false;
                    }
                }
            }

            if (anyNonZero) {
                auto tile = std::make_shared<core::Tile>(core::PixelFormat::Rgba8Premul, false);
                std::memcpy(tile->data(), tileBuf, sizeof(tileBuf));
                tile->setFullyOpaque(allOpaque);
                wo.tiles.emplace_back(coord, std::move(tile));
            }

            if (((i - beginIdx) & 31U) == 31U) {
                const std::size_t cur = doneTiles.fetch_add(32, std::memory_order_relaxed) + 32;
                if (wIdx == 0 && onProgress) {
                    const int pct = std::min(95, 5 + static_cast<int>((cur * 90U) / std::max<std::size_t>(1, srcTiles.size())));
                    report(pct, QStringLiteral("正在提取「%1」... (%2%)").arg(result.suggestedLayerName).arg(pct));
                }
            }
        }
    };

    if (workerCount > 1) {
        std::vector<std::thread> threads;
        threads.reserve(workerCount);
        const std::size_t chunk = (srcTiles.size() + workerCount - 1) / workerCount;
        for (std::size_t wi = 0; wi < workerCount; ++wi) {
            const std::size_t b = wi * chunk;
            const std::size_t e = std::min(srcTiles.size(), b + chunk);
            if (b < e) {
                threads.emplace_back(processRange, wi, b, e);
            }
        }
        for (auto& t : threads) {
            t.join();
        }
    } else {
        processRange(0, 0, srcTiles.size());
    }

    if (isCancelled()) {
        result.cancelled = true;
        return result;
    }

    std::size_t totalOutTiles = 0;
    std::uint64_t totalHit = 0;
    std::uint64_t totalValid = 0;
    for (const auto& wo : workerOutputs) {
        totalOutTiles += wo.tiles.size();
        totalHit += wo.hitPixels;
        totalValid += wo.validPixels;
    }

    outDevice->reserveTiles(totalOutTiles);
    for (auto& wo : workerOutputs) {
        for (auto& kv : wo.tiles) {
            outDevice->setTile(kv.first, std::move(kv.second));
        }
    }

    result.ok = true;
    result.empty = (totalOutTiles == 0);
    result.coveragePercent = (totalValid > 0)
        ? (static_cast<double>(totalHit) * 100.0 / static_cast<double>(totalValid))
        : 0.0;
    result.extractedDevice = std::move(outDevice);
    report(100, QStringLiteral("提取完成"));
    return result;
}

} // namespace yh::algo
