#include "algo/AutoColorOps.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <opencv2/calib3d.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/mcc.hpp>
#include <opencv2/mcc/ccm.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace yh::algo {

namespace {

constexpr double kPi = 3.14159265358979323846;

// 标准 24 色卡物理网格模型（与 OpenCV MCC24 完全一致）：
// 外框 [0, 16.75] x [0, 11.25]，色块 2.50 x 2.50，外边距/间隔 0.25，步距 2.75
constexpr double kCardPhysicalW = 16.75;
constexpr double kCardPhysicalH = 11.25;
constexpr double kCardMargin = 0.25;
constexpr double kCardPitch = 2.75;
constexpr double kCardPatchSize = 2.50;

// D50 2° CIE 标准白点
constexpr double kD50Xn = 0.96422;
constexpr double kD50Yn = 1.00000;
constexpr double kD50Zn = 0.82521;

inline double clamp01d(double v) noexcept
{
    return std::clamp(v, 0.0, 1.0);
}

inline float clamp01f(float v) noexcept
{
    return std::clamp(v, 0.0f, 1.0f);
}

inline std::uint8_t floatToByte(double v01) noexcept
{
    return static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(clamp01d(v01) * 255.0)), 0, 255));
}

inline double srgbToLinear(double c) noexcept
{
    c = clamp01d(c);
    return (c <= 0.04045) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4);
}

inline double linearToSrgb(double c) noexcept
{
    c = clamp01d(c);
    return (c <= 0.0031308) ? (12.92 * c) : (1.055 * std::pow(c, 1.0 / 2.4) - 0.055);
}

inline double labF(double t) noexcept
{
    constexpr double kEps = 216.0 / 24389.0;
    constexpr double kKappa = 24389.0 / 27.0;
    return (t > kEps) ? std::cbrt(t) : ((kKappa * t + 16.0) / 116.0);
}

inline double labFInv(double f) noexcept
{
    constexpr double kDelta = 6.0 / 29.0;
    if (f > kDelta) {
        return f * f * f;
    }
    return 3.0 * kDelta * kDelta * (f - 4.0 / 29.0);
}

struct PatchSeed {
    const char* code;
    const char* nameZh;
    const char* nameEn;
    double L;
    double a;
    double b;
};

// 官方 Calibrite / X-Rite ColorChecker Classic（2014 年 11 月后新版）CIE L*a*b* (D50, 2°)
constexpr std::array<PatchSeed, 24> kCalibriteNewSeeds = {{
    {"A1", "深肤色", "Dark Skin", 37.54, 14.37, 14.92},
    {"B1", "浅肤色", "Light Skin", 64.66, 19.27, 17.50},
    {"C1", "蓝天", "Blue Sky", 49.32, -3.82, -22.54},
    {"D1", "树叶", "Foliage", 43.46, -12.74, 22.72},
    {"E1", "蓝花", "Blue Flower", 54.94, 9.61, -24.79},
    {"F1", "蓝绿", "Bluish Green", 70.48, -32.26, -0.37},
    {"A2", "橙色", "Orange", 62.73, 35.83, 56.50},
    {"B2", "紫蓝", "Purplish Blue", 39.43, 10.75, -45.17},
    {"C2", "中红", "Moderate Red", 50.57, 48.64, 16.67},
    {"D2", "紫色", "Purple", 30.10, 22.54, -20.87},
    {"E2", "黄绿", "Yellow Green", 71.77, -24.13, 58.19},
    {"F2", "橙黄", "Orange Yellow", 71.51, 18.24, 67.37},
    {"A3", "蓝色", "Blue", 28.78, 14.18, -50.30},
    {"B3", "绿色", "Green", 55.26, -38.34, 31.37},
    {"C3", "红色", "Red", 41.10, 51.05, 28.62},
    {"D3", "黄色", "Yellow", 81.80, 2.67, 80.41},
    {"E3", "洋红", "Magenta", 50.63, 51.28, -14.12},
    {"F3", "青色", "Cyan", 49.57, -29.71, -28.32},
    {"A4", "白色 9.5", "White 9.5", 95.19, -1.03, 2.93},
    {"B4", "中性灰 8", "Neutral 8", 81.29, -0.57, 0.44},
    {"C4", "中性灰 6.5", "Neutral 6.5", 66.89, -0.75, -0.06},
    {"D4", "中性灰 5", "Neutral 5", 50.76, -0.13, 0.14},
    {"E4", "中性灰 3.5", "Neutral 3.5", 35.63, -0.46, -0.48},
    {"F4", "黑色 2", "Black 2", 20.64, 0.07, -0.46},
}};

// 经典 Macbeth ColorChecker（2014 年 11 月前旧版）CIE L*a*b* (D50, 2°)
constexpr std::array<PatchSeed, 24> kClassicLegacySeeds = {{
    {"A1", "深肤色", "Dark Skin", 37.986, 13.555, 14.059},
    {"B1", "浅肤色", "Light Skin", 65.711, 18.130, 17.810},
    {"C1", "蓝天", "Blue Sky", 49.927, -4.880, -21.925},
    {"D1", "树叶", "Foliage", 43.139, -13.095, 21.905},
    {"E1", "蓝花", "Blue Flower", 55.112, 8.844, -25.399},
    {"F1", "蓝绿", "Bluish Green", 70.719, -33.395, 0.199},
    {"A2", "橙色", "Orange", 62.661, 36.067, 57.096},
    {"B2", "紫蓝", "Purplish Blue", 40.020, 10.410, -45.964},
    {"C2", "中红", "Moderate Red", 51.124, 48.239, 16.248},
    {"D2", "紫色", "Purple", 30.325, 22.976, -21.587},
    {"E2", "黄绿", "Yellow Green", 72.532, -23.709, 57.255},
    {"F2", "橙黄", "Orange Yellow", 71.941, 19.363, 67.857},
    {"A3", "蓝色", "Blue", 28.778, 14.179, -50.297},
    {"B3", "绿色", "Green", 55.261, -38.342, 31.370},
    {"C3", "红色", "Red", 42.101, 53.378, 28.190},
    {"D3", "黄色", "Yellow", 81.733, 4.039, 79.819},
    {"E3", "洋红", "Magenta", 51.935, 49.986, -14.574},
    {"F3", "青色", "Cyan", 51.038, -28.631, -28.638},
    {"A4", "白色 9.5", "White 9.5", 96.539, -0.425, 1.186},
    {"B4", "中性灰 8", "Neutral 8", 81.257, -0.638, -0.335},
    {"C4", "中性灰 6.5", "Neutral 6.5", 66.766, -0.734, -0.504},
    {"D4", "中性灰 5", "Neutral 5", 50.867, -0.153, -0.270},
    {"E4", "中性灰 3.5", "Neutral 3.5", 35.656, -0.421, -1.231},
    {"F4", "黑色 2", "Black 2", 20.461, -0.079, -0.973},
}};

std::array<ColorCardPatchSpec, 24> buildSpecs(const std::array<PatchSeed, 24>& seeds)
{
    std::array<ColorCardPatchSpec, 24> out;
    for (std::size_t i = 0; i < 24; ++i) {
        ColorCardPatchSpec& spec = out[i];
        spec.index = static_cast<int>(i + 1);
        spec.code = QString::fromLatin1(seeds[i].code);
        spec.nameZh = QString::fromUtf8(seeds[i].nameZh);
        spec.nameEn = QString::fromLatin1(seeds[i].nameEn);
        spec.refLabD50 = {seeds[i].L, seeds[i].a, seeds[i].b};
        spec.refSrgb = labD50ToSrgb(seeds[i].L, seeds[i].a, seeds[i].b);
    }
    return out;
}

// 将云画原生 RGBA8（预乘或直通）安全转换为 OpenCV BGR8（透明区域填中性暗底）
cv::Mat rgba8ViewToBgrMat(const Rgba8View& view)
{
    if (!view.isValid()) {
        return {};
    }
    cv::Mat bgr(view.height, view.width, CV_8UC3);
    for (int y = 0; y < view.height; ++y) {
        const std::uint8_t* src = view.data + static_cast<std::ptrdiff_t>(y) * view.strideBytes;
        std::uint8_t* dst = bgr.ptr<std::uint8_t>(y);
        for (int x = 0; x < view.width; ++x) {
            const std::uint8_t r = src[x * 4 + 0];
            const std::uint8_t g = src[x * 4 + 1];
            const std::uint8_t b = src[x * 4 + 2];
            const std::uint8_t a = src[x * 4 + 3];
            if (a == 255) {
                dst[x * 3 + 0] = b;
                dst[x * 3 + 1] = g;
                dst[x * 3 + 2] = r;
            } else if (a == 0) {
                dst[x * 3 + 0] = 0;
                dst[x * 3 + 1] = 0;
                dst[x * 3 + 2] = 0;
            } else if (view.premultiplied) {
                const int invHalf = a / 2;
                dst[x * 3 + 0] = static_cast<std::uint8_t>(std::min(255, (static_cast<int>(b) * 255 + invHalf) / a));
                dst[x * 3 + 1] = static_cast<std::uint8_t>(std::min(255, (static_cast<int>(g) * 255 + invHalf) / a));
                dst[x * 3 + 2] = static_cast<std::uint8_t>(std::min(255, (static_cast<int>(r) * 255 + invHalf) / a));
            } else {
                dst[x * 3 + 0] = b;
                dst[x * 3 + 1] = g;
                dst[x * 3 + 2] = r;
            }
        }
    }
    return bgr;
}

cv::Mat resizeToMaxEdge(const cv::Mat& src, int maxEdge, double& outScaleX, double& outScaleY)
{
    const int longest = std::max(src.cols, src.rows);
    if (longest <= maxEdge || maxEdge <= 0) {
        outScaleX = 1.0;
        outScaleY = 1.0;
        return src;
    }
    const double ratio = static_cast<double>(maxEdge) / static_cast<double>(longest);
    const int dstW = std::max(1, static_cast<int>(std::lround(src.cols * ratio)));
    const int dstH = std::max(1, static_cast<int>(std::lround(src.rows * ratio)));
    cv::Mat resized;
    cv::resize(src, resized, cv::Size(dstW, dstH), 0.0, 0.0, cv::INTER_AREA);
    outScaleX = static_cast<double>(src.cols) / static_cast<double>(dstW);
    outScaleY = static_cast<double>(src.rows) / static_cast<double>(dstH);
    return resized;
}

// OpenCV MCC24 三阶段稳健检测（默认 -> 宽松 -> Lab L 通道 CLAHE 局部对比度增强）
bool detectMcc24InBgr(
    const cv::Mat& bgr,
    std::array<QPointF, 4>& outCorners,
    double& outConfidence)
{
    if (bgr.empty() || bgr.cols < 48 || bgr.rows < 48) {
        return false;
    }

    auto tryDetect = [&](const cv::Mat& inputBgr, const cv::Ptr<cv::mcc::DetectorParameters>& params) -> bool {
        try {
            cv::Ptr<cv::mcc::CCheckerDetector> detector = cv::mcc::CCheckerDetector::create();
            if (!detector || !detector->process(inputBgr, cv::mcc::MCC24, 1, false, params)) {
                return false;
            }
            cv::Ptr<cv::mcc::CChecker> checker = detector->getBestColorChecker();
            if (!checker) {
                return false;
            }
            const std::vector<cv::Point2f> box = checker->getBox();
            if (box.size() != 4) {
                return false;
            }
            const double area = std::abs(cv::contourArea(box));
            if (area < 160.0) {
                return false;
            }
            for (int i = 0; i < 4; ++i) {
                const auto& pt = box[static_cast<std::size_t>(i)];
                if (!std::isfinite(pt.x) || !std::isfinite(pt.y)) {
                    return false;
                }
                outCorners[static_cast<std::size_t>(i)] = QPointF(static_cast<double>(pt.x), static_cast<double>(pt.y));
            }
            const double cost = static_cast<double>(checker->getCost());
            outConfidence = std::clamp(1.0 / (1.0 + std::max(0.0, cost)), 0.0, 1.0);
            return true;
        } catch (const cv::Exception&) {
            return false;
        }
    };

    auto defaultParams = cv::mcc::DetectorParameters::create();
    defaultParams->minImageSize = std::min({1000, bgr.cols, bgr.rows});
    if (tryDetect(bgr, defaultParams)) {
        return true;
    }

    auto relaxedParams = cv::mcc::DetectorParameters::create();
    relaxedParams->minImageSize = std::min({640, bgr.cols, bgr.rows});
    relaxedParams->minContoursArea = 36.0;
    relaxedParams->minContourLengthAllowed = 24;
    relaxedParams->minInterContourDistance = 16;
    relaxedParams->minContourSolidity = 0.80;
    relaxedParams->maxError = 0.16f;
    if (tryDetect(bgr, relaxedParams)) {
        return true;
    }

    // 针对暗沉/低对比度古画扫描的 Lab 亮度局部增强兜底
    cv::Mat lab;
    cv::cvtColor(bgr, lab, cv::COLOR_BGR2Lab);
    std::vector<cv::Mat> labPlanes;
    cv::split(lab, labPlanes);
    auto clahe = cv::createCLAHE(2.5, cv::Size(8, 8));
    clahe->apply(labPlanes[0], labPlanes[0]);
    cv::merge(labPlanes, lab);
    cv::Mat enhanced;
    cv::cvtColor(lab, enhanced, cv::COLOR_Lab2BGR);
    return tryDetect(enhanced, relaxedParams);
}

// 20% 截尾均值（抗反光高光点与古画尘埃噪点）
double trimmedMean(std::vector<double>& vals)
{
    if (vals.empty()) {
        return 0.0;
    }
    std::sort(vals.begin(), vals.end());
    const std::size_t n = vals.size();
    const std::size_t trim = n / 5;
    const std::size_t begin = (trim * 2 < n) ? trim : 0;
    const std::size_t end = (trim * 2 < n) ? (n - trim) : n;
    double sum = 0.0;
    for (std::size_t i = begin; i < end; ++i) {
        sum += vals[i];
    }
    return sum / static_cast<double>(std::max<std::size_t>(1, end - begin));
}

// 按物理比例在每个色块中央 50% 安全区执行 13x13（169 点）全分辨率截尾均值采样
bool samplePatchesFromRegionReader(
    const QSize& fullImageSize,
    const RegionSampleFn& readFullResRegion,
    const std::array<QPointF, 4>& cornersImg,
    std::array<std::array<double, 3>, 24>& outRgb01,
    std::array<QPointF, 24>& outCenters,
    std::array<bool, 24>& outSaturated,
    QString& outError)
{
    const int imgW = fullImageSize.width();
    const int imgH = fullImageSize.height();
    if (imgW <= 0 || imgH <= 0 || !readFullResRegion) {
        outError = QStringLiteral("图像尺寸或像素读取接口无效。");
        return false;
    }

    const std::vector<cv::Point2f> srcQuad = {
        cv::Point2f(0.0f, 0.0f),
        cv::Point2f(static_cast<float>(kCardPhysicalW), 0.0f),
        cv::Point2f(static_cast<float>(kCardPhysicalW), static_cast<float>(kCardPhysicalH)),
        cv::Point2f(0.0f, static_cast<float>(kCardPhysicalH)),
    };
    std::vector<cv::Point2f> dstQuad(4);
    for (int i = 0; i < 4; ++i) {
        dstQuad[static_cast<std::size_t>(i)] = cv::Point2f(
            static_cast<float>(cornersImg[static_cast<std::size_t>(i)].x()),
            static_cast<float>(cornersImg[static_cast<std::size_t>(i)].y()));
    }

    if (std::abs(cv::contourArea(dstQuad)) < 64.0) {
        outError = QStringLiteral("色卡四个角点围成的区域过小或退化，请重新调整角点位置。");
        return false;
    }

    const cv::Mat H = cv::getPerspectiveTransform(srcQuad, dstQuad);
    if (H.empty() || !cv::checkRange(H)) {
        outError = QStringLiteral("无法计算色卡透视变换矩阵，请确认四个角点未发生自交叉。");
        return false;
    }

    auto mapCardPt = [&](double cx, double cy) -> QPointF {
        const double* m0 = H.ptr<double>(0);
        const double* m1 = H.ptr<double>(1);
        const double* m2 = H.ptr<double>(2);
        const double w = m2[0] * cx + m2[1] * cy + m2[2];
        if (std::abs(w) < 1e-9) {
            return {};
        }
        return {(m0[0] * cx + m0[1] * cy + m0[2]) / w, (m1[0] * cx + m1[1] * cy + m1[2]) / w};
    };

    constexpr int kGridN = 13;
    std::vector<double> rs;
    std::vector<double> gs;
    std::vector<double> bs;
    rs.reserve(kGridN * kGridN);
    gs.reserve(kGridN * kGridN);
    bs.reserve(kGridN * kGridN);

    std::vector<std::uint8_t> patchBuf;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 6; ++col) {
            const std::size_t idx = static_cast<std::size_t>(row * 6 + col);
            const double cxCenter = kCardMargin + col * kCardPitch + kCardPatchSize * 0.5;
            const double cyCenter = kCardMargin + row * kCardPitch + kCardPatchSize * 0.5;
            outCenters[idx] = mapCardPt(cxCenter, cyCenter);

            const double x0 = kCardMargin + col * kCardPitch + kCardPatchSize * 0.25;
            const double x1 = kCardMargin + col * kCardPitch + kCardPatchSize * 0.75;
            const double y0 = kCardMargin + row * kCardPitch + kCardPatchSize * 0.25;
            const double y1 = kCardMargin + row * kCardPitch + kCardPatchSize * 0.75;

            const std::array<QPointF, 4> patchCorners = {
                mapCardPt(x0, y0),
                mapCardPt(x1, y0),
                mapCardPt(x1, y1),
                mapCardPt(x0, y1),
            };
            double minX = patchCorners[0].x();
            double maxX = patchCorners[0].x();
            double minY = patchCorners[0].y();
            double maxY = patchCorners[0].y();
            for (int k = 1; k < 4; ++k) {
                minX = std::min(minX, patchCorners[static_cast<std::size_t>(k)].x());
                maxX = std::max(maxX, patchCorners[static_cast<std::size_t>(k)].x());
                minY = std::min(minY, patchCorners[static_cast<std::size_t>(k)].y());
                maxY = std::max(maxY, patchCorners[static_cast<std::size_t>(k)].y());
            }

            const int rx0 = std::clamp(static_cast<int>(std::floor(minX)) - 1, 0, imgW - 1);
            const int ry0 = std::clamp(static_cast<int>(std::floor(minY)) - 1, 0, imgH - 1);
            const int rx1 = std::clamp(static_cast<int>(std::ceil(maxX)) + 1, rx0 + 1, imgW);
            const int ry1 = std::clamp(static_cast<int>(std::ceil(maxY)) + 1, ry0 + 1, imgH);
            const QRect fetchRect(rx0, ry0, rx1 - rx0, ry1 - ry0);

            int stride = 0;
            patchBuf.clear();
            if (!readFullResRegion(fetchRect, patchBuf, stride)
                || stride < fetchRect.width() * 4
                || static_cast<int>(patchBuf.size()) < stride * fetchRect.height()) {
                outError = QStringLiteral("读取色块 #%1 区域像素失败。").arg(static_cast<int>(idx + 1));
                return false;
            }

            rs.clear();
            gs.clear();
            bs.clear();
            for (int gy = 0; gy < kGridN; ++gy) {
                const double ty = static_cast<double>(gy) / static_cast<double>(kGridN - 1);
                const double cy = y0 + (y1 - y0) * ty;
                for (int gx = 0; gx < kGridN; ++gx) {
                    const double tx = static_cast<double>(gx) / static_cast<double>(kGridN - 1);
                    const double cx = x0 + (x1 - x0) * tx;
                    const QPointF pImg = mapCardPt(cx, cy);
                    const int lx = std::clamp(
                        static_cast<int>(std::lround(pImg.x())) - fetchRect.left(), 0, fetchRect.width() - 1);
                    const int ly = std::clamp(
                        static_cast<int>(std::lround(pImg.y())) - fetchRect.top(), 0, fetchRect.height() - 1);
                    const std::uint8_t* px = patchBuf.data()
                        + static_cast<std::ptrdiff_t>(ly) * stride
                        + static_cast<std::ptrdiff_t>(lx) * 4;
                    const std::uint8_t a = px[3];
                    if (a == 0) {
                        continue;
                    }
                    double r = static_cast<double>(px[0]);
                    double g = static_cast<double>(px[1]);
                    double b = static_cast<double>(px[2]);
                    if (a < 255) {
                        const double invA = 255.0 / static_cast<double>(a);
                        r = std::min(255.0, r * invA);
                        g = std::min(255.0, g * invA);
                        b = std::min(255.0, b * invA);
                    }
                    rs.push_back(r / 255.0);
                    gs.push_back(g / 255.0);
                    bs.push_back(b / 255.0);
                }
            }

            if (rs.empty()) {
                outRgb01[idx] = {0.0, 0.0, 0.0};
                outSaturated[idx] = true;
            } else {
                const double mr = clamp01d(trimmedMean(rs));
                const double mg = clamp01d(trimmedMean(gs));
                const double mb = clamp01d(trimmedMean(bs));
                outRgb01[idx] = {mr, mg, mb};
                const double maxC = std::max({mr, mg, mb});
                const double minC = std::min({mr, mg, mb});
                outSaturated[idx] = (maxC >= 253.0 / 255.0) || (minC <= 2.0 / 255.0);
            }
        }
    }
    return true;
}

bool fitOpenCvCcmToLut(
    const std::array<std::array<double, 3>, 24>& measuredRgb01,
    const std::array<ColorCardPatchSpec, 24>& specs,
    const std::array<bool, 24>& saturatedFlags,
    const AutoColorCalibrationOptions& options,
    std::vector<float>& outLutRgb,
    QString& outMethodUsed,
    QString& outWarning,
    QString& outError)
{
    cv::Mat srcMat(24, 1, CV_64FC3);
    cv::Mat refMat(24, 1, CV_64FC3);
    int nonSaturatedCount = 0;
    for (int i = 0; i < 24; ++i) {
        const auto& m = measuredRgb01[static_cast<std::size_t>(i)];
        srcMat.at<cv::Vec3d>(i, 0) = cv::Vec3d(m[0], m[1], m[2]);

        const Rgb8 refC = specs[static_cast<std::size_t>(i)].refSrgb;
        refMat.at<cv::Vec3d>(i, 0) = cv::Vec3d(
            static_cast<double>(refC.r) / 255.0,
            static_cast<double>(refC.g) / 255.0,
            static_cast<double>(refC.b) / 255.0);
        if (!saturatedFlags[static_cast<std::size_t>(i)]) {
            ++nonSaturatedCount;
        }
    }

    const bool useSatFilter = options.excludeSaturatedPatches && nonSaturatedCount >= 10;
    const int satCount = 24 - nonSaturatedCount;
    if (satCount > 0) {
        if (useSatFilter) {
            outWarning = QStringLiteral("检测到 %1 个过曝或死黑色块，拟合时已自动剔除。").arg(satCount);
        } else if (options.excludeSaturatedPatches) {
            outWarning = QStringLiteral("检测到 %1 个饱和色块，数量过多已保留全部 24 块以保证求解稳定。").arg(satCount);
        }
    }

    auto buildLutWithModel = [&](AutoCalibrationModelType modelType,
                                 AutoCalibrationDistanceMetric metric,
                                 bool filterSat,
                                 std::vector<float>& lutOut) -> bool {
        cv::ccm::ColorCorrectionModel model(srcMat, refMat, cv::ccm::COLOR_SPACE_sRGB);
        model.setColorSpace(cv::ccm::COLOR_SPACE_sRGB);
        model.setInitialMethod(cv::ccm::INITIAL_METHOD_LEAST_SQUARE);
        model.setMaxCount(5000);
        model.setEpsilon(1e-4);

        switch (modelType) {
        case AutoCalibrationModelType::PolyLinearCcm3x3:
            model.setLinear(cv::ccm::LINEARIZATION_COLORPOLYFIT);
            model.setLinearDegree(3);
            model.setCCM_TYPE(cv::ccm::CCM_3x3);
            break;
        case AutoCalibrationModelType::LogPolyLinearCcm3x3:
            model.setLinear(cv::ccm::LINEARIZATION_COLORLOGPOLYFIT);
            model.setLinearDegree(3);
            model.setCCM_TYPE(cv::ccm::CCM_3x3);
            break;
        case AutoCalibrationModelType::GammaCcm3x3:
            model.setLinear(cv::ccm::LINEARIZATION_GAMMA);
            model.setLinearGamma(2.2);
            model.setCCM_TYPE(cv::ccm::CCM_3x3);
            break;
        case AutoCalibrationModelType::GammaCcm4x3:
            model.setLinear(cv::ccm::LINEARIZATION_GAMMA);
            model.setLinearGamma(2.2);
            model.setCCM_TYPE(cv::ccm::CCM_4x3);
            break;
        }

        switch (metric) {
        case AutoCalibrationDistanceMetric::Cie2000:
            model.setDistance(cv::ccm::DISTANCE_CIE2000);
            break;
        case AutoCalibrationDistanceMetric::RgbEuclidean:
            model.setDistance(cv::ccm::DISTANCE_RGB);
            break;
        }

        if (filterSat) {
            model.setSaturatedThreshold(0.01, 0.985);
        } else {
            model.setSaturatedThreshold(0.0, 1.0);
        }

        model.run();
        const cv::Mat ccm = model.getCCM();
        if (ccm.empty() || !cv::checkRange(ccm)) {
            return false;
        }

        constexpr int N = AutoColorLut3D::kGridSize;
        cv::Mat inGrid(N * N, N, CV_64FC3);
        constexpr double kInv = 1.0 / static_cast<double>(N - 1);
        for (int b = 0; b < N; ++b) {
            const double bf = static_cast<double>(b) * kInv;
            for (int g = 0; g < N; ++g) {
                const double gf = static_cast<double>(g) * kInv;
                auto* rowPtr = inGrid.ptr<cv::Vec3d>(b * N + g);
                for (int r = 0; r < N; ++r) {
                    rowPtr[r] = cv::Vec3d(static_cast<double>(r) * kInv, gf, bf);
                }
            }
        }

        const cv::Mat outGrid = model.infer(inGrid, false);
        if (outGrid.empty() || outGrid.rows != N * N || outGrid.cols != N || outGrid.channels() != 3) {
            return false;
        }

        lutOut.resize(AutoColorLut3D::kExpectedFloatCount);
        for (int b = 0; b < N; ++b) {
            for (int g = 0; g < N; ++g) {
                const auto* rowPtr = outGrid.ptr<cv::Vec3d>(b * N + g);
                const std::size_t rowOffset =
                    (static_cast<std::size_t>(b) * N + static_cast<std::size_t>(g)) * N * 3U;
                for (int r = 0; r < N; ++r) {
                    const cv::Vec3d& v = rowPtr[r];
                    const float rf = std::isfinite(v[0]) ? static_cast<float>(clamp01d(v[0])) : 0.0f;
                    const float gf = std::isfinite(v[1]) ? static_cast<float>(clamp01d(v[1])) : 0.0f;
                    const float bf = std::isfinite(v[2]) ? static_cast<float>(clamp01d(v[2])) : 0.0f;
                    const std::size_t idx = rowOffset + static_cast<std::size_t>(r) * 3U;
                    lutOut[idx + 0] = rf;
                    lutOut[idx + 1] = gf;
                    lutOut[idx + 2] = bf;
                }
            }
        }
        return true;
    };

    try {
        if (buildLutWithModel(options.modelType, options.distanceMetric, useSatFilter, outLutRgb)) {
            outMethodUsed = autoCalibrationModelTypeName(options.modelType);
            return true;
        }
    } catch (const cv::Exception&) {
        // 回退至稳健模型
    }

    try {
        if (buildLutWithModel(
                AutoCalibrationModelType::GammaCcm3x3,
                AutoCalibrationDistanceMetric::RgbEuclidean,
                false,
                outLutRgb)) {
            outMethodUsed = autoCalibrationModelTypeName(AutoCalibrationModelType::GammaCcm3x3);
            if (!outWarning.isEmpty()) {
                outWarning += QStringLiteral("\n");
            }
            outWarning += QStringLiteral("高阶模型在当前样本上收敛不稳定，已自动切换为稳健 Gamma + CCM 3×3 模型。");
            return true;
        }
    } catch (const cv::Exception& e) {
        outError = QStringLiteral("OpenCV CCM 模型求解失败：%1").arg(QString::fromUtf8(e.what()));
        return false;
    }

    outError = QStringLiteral("无法根据当前 24 个色块拟合有效校色模型，请检查色卡定位与朝向。");
    return false;
}

} // namespace

QString colorCardStandardName(ColorCardStandard standard)
{
    switch (standard) {
    case ColorCardStandard::CalibriteClassicNew:
        return QStringLiteral("Calibrite Classic 24 (新版)");
    case ColorCardStandard::ColorCheckerClassicLegacy:
        return QStringLiteral("ColorChecker Classic 24 (经典版)");
    }
    return QStringLiteral("Calibrite Classic 24 (新版)");
}

QString autoCalibrationModelTypeName(AutoCalibrationModelType modelType)
{
    switch (modelType) {
    case AutoCalibrationModelType::PolyLinearCcm3x3:
        return QStringLiteral("多项式线性化 + CCM 3×3");
    case AutoCalibrationModelType::LogPolyLinearCcm3x3:
        return QStringLiteral("对数多项式 + CCM 3×3");
    case AutoCalibrationModelType::GammaCcm3x3:
        return QStringLiteral("Gamma 线性化 + CCM 3×3");
    case AutoCalibrationModelType::GammaCcm4x3:
        return QStringLiteral("Gamma 线性化 + CCM 4×3");
    }
    return QStringLiteral("多项式线性化 + CCM 3×3");
}

QString autoCalibrationDistanceMetricName(AutoCalibrationDistanceMetric metric)
{
    switch (metric) {
    case AutoCalibrationDistanceMetric::Cie2000:
        return QStringLiteral("CIE ΔE2000");
    case AutoCalibrationDistanceMetric::RgbEuclidean:
        return QStringLiteral("RGB 欧氏距离");
    }
    return QStringLiteral("CIE ΔE2000");
}

const std::array<ColorCardPatchSpec, 24>& colorCardReferenceSpecs(ColorCardStandard standard)
{
    static const std::array<ColorCardPatchSpec, 24> kNewSpecs = buildSpecs(kCalibriteNewSeeds);
    static const std::array<ColorCardPatchSpec, 24> kLegacySpecs = buildSpecs(kClassicLegacySeeds);
    return (standard == ColorCardStandard::ColorCheckerClassicLegacy) ? kLegacySpecs : kNewSpecs;
}

std::array<double, 3> srgbToLabD50(double r01, double g01, double b01) noexcept
{
    const double lr = srgbToLinear(r01);
    const double lg = srgbToLinear(g01);
    const double lb = srgbToLinear(b01);

    const double x65 = 0.4124564 * lr + 0.3575761 * lg + 0.1804375 * lb;
    const double y65 = 0.2126729 * lr + 0.7151522 * lg + 0.0721750 * lb;
    const double z65 = 0.0193339 * lr + 0.1191920 * lg + 0.9503041 * lb;

    // Bradford 色度适应：D65 -> D50
    const double x50 = 1.0478112 * x65 + 0.0228866 * y65 - 0.0501270 * z65;
    const double y50 = 0.0295424 * x65 + 0.9904844 * y65 - 0.0170491 * z65;
    const double z50 = -0.0092345 * x65 + 0.0150436 * y65 + 0.7521316 * z65;

    const double fx = labF(x50 / kD50Xn);
    const double fy = labF(y50 / kD50Yn);
    const double fz = labF(z50 / kD50Zn);
    return {116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz)};
}

Rgb8 labD50ToSrgb(double L, double a, double b) noexcept
{
    const double fy = (L + 16.0) / 116.0;
    const double fx = a / 500.0 + fy;
    const double fz = fy - b / 200.0;

    const double x50 = kD50Xn * labFInv(fx);
    const double y50 = kD50Yn * labFInv(fy);
    const double z50 = kD50Zn * labFInv(fz);

    // Bradford 色度适应：D50 -> D65
    const double x65 = 0.9555766 * x50 - 0.0230393 * y50 + 0.0631636 * z50;
    const double y65 = -0.0282895 * x50 + 1.0099416 * y50 + 0.0210077 * z50;
    const double z65 = 0.0122982 * x50 - 0.0204830 * y50 + 1.3299098 * z50;

    const double lr = 3.2404542 * x65 - 1.5371385 * y65 - 0.4985314 * z65;
    const double lg = -0.9692660 * x65 + 1.8760108 * y65 + 0.0415560 * z65;
    const double lb = 0.0556434 * x65 - 0.2040259 * y65 + 1.0572252 * z65;

    return Rgb8{
        floatToByte(linearToSrgb(lr)),
        floatToByte(linearToSrgb(lg)),
        floatToByte(linearToSrgb(lb)),
    };
}

double computeCiede2000(const std::array<double, 3>& lab1, const std::array<double, 3>& lab2) noexcept
{
    const double L1 = lab1[0];
    const double a1 = lab1[1];
    const double b1 = lab1[2];
    const double L2 = lab2[0];
    const double a2 = lab2[1];
    const double b2 = lab2[2];

    const double C1 = std::hypot(a1, b1);
    const double C2 = std::hypot(a2, b2);
    const double Cbar = 0.5 * (C1 + C2);
    const double Cbar7 = std::pow(Cbar, 7.0);
    const double pow25_7 = std::pow(25.0, 7.0);
    const double G = 0.5 * (1.0 - std::sqrt(Cbar7 / (Cbar7 + pow25_7)));

    const double a1p = (1.0 + G) * a1;
    const double a2p = (1.0 + G) * a2;
    const double C1p = std::hypot(a1p, b1);
    const double C2p = std::hypot(a2p, b2);

    auto hueDeg = [](double y, double x) noexcept -> double {
        if (std::abs(x) < 1e-12 && std::abs(y) < 1e-12) {
            return 0.0;
        }
        double h = std::atan2(y, x) * (180.0 / kPi);
        if (h < 0.0) {
            h += 360.0;
        }
        return h;
    };

    const double h1p = hueDeg(b1, a1p);
    const double h2p = hueDeg(b2, a2p);

    const double dLp = L2 - L1;
    const double dCp = C2p - C1p;

    double dhp = 0.0;
    if (C1p * C2p > 1e-12) {
        double diff = h2p - h1p;
        if (diff > 180.0) {
            diff -= 360.0;
        } else if (diff < -180.0) {
            diff += 360.0;
        }
        dhp = diff;
    }
    const double dHp = 2.0 * std::sqrt(C1p * C2p) * std::sin((dhp * 0.5) * (kPi / 180.0));

    const double Lbarp = 0.5 * (L1 + L2);
    const double Cbarp = 0.5 * (C1p + C2p);

    double Hbarp = h1p + h2p;
    if (C1p * C2p > 1e-12) {
        if (std::abs(h1p - h2p) <= 180.0) {
            Hbarp = 0.5 * (h1p + h2p);
        } else if ((h1p + h2p) < 360.0) {
            Hbarp = 0.5 * (h1p + h2p + 360.0);
        } else {
            Hbarp = 0.5 * (h1p + h2p - 360.0);
        }
    }

    const double deg2rad = kPi / 180.0;
    const double T = 1.0
        - 0.17 * std::cos((Hbarp - 30.0) * deg2rad)
        + 0.24 * std::cos((2.0 * Hbarp) * deg2rad)
        + 0.32 * std::cos((3.0 * Hbarp + 6.0) * deg2rad)
        - 0.20 * std::cos((4.0 * Hbarp - 63.0) * deg2rad);

    const double dTheta = 30.0 * std::exp(-std::pow((Hbarp - 275.0) / 25.0, 2.0));
    const double Cbarp7 = std::pow(Cbarp, 7.0);
    const double Rc = 2.0 * std::sqrt(Cbarp7 / (Cbarp7 + pow25_7));

    const double Lbar50Sq = (Lbarp - 50.0) * (Lbarp - 50.0);
    const double Sl = 1.0 + (0.015 * Lbar50Sq) / std::sqrt(20.0 + Lbar50Sq);
    const double Sc = 1.0 + 0.045 * Cbarp;
    const double Sh = 1.0 + 0.015 * Cbarp * T;
    const double Rt = -std::sin(2.0 * dTheta * deg2rad) * Rc;

    const double termL = dLp / Sl;
    const double termC = dCp / Sc;
    const double termH = dHp / Sh;
    return std::sqrt(termL * termL + termC * termC + termH * termH + Rt * termC * termH);
}

HsbColor rgbToHsb(Rgb8 rgb) noexcept
{
    const double rf = rgb.r / 255.0;
    const double gf = rgb.g / 255.0;
    const double bf = rgb.b / 255.0;
    const double maxC = std::max({rf, gf, bf});
    const double minC = std::min({rf, gf, bf});
    const double delta = maxC - minC;

    HsbColor out;
    out.b = maxC * 100.0;
    out.s = (maxC > 1e-9) ? (delta / maxC) * 100.0 : 0.0;
    if (delta <= 1e-9) {
        out.h = 0.0;
    } else if (maxC == rf) {
        out.h = 60.0 * std::fmod((gf - bf) / delta, 6.0);
    } else if (maxC == gf) {
        out.h = 60.0 * (((bf - rf) / delta) + 2.0);
    } else {
        out.h = 60.0 * (((rf - gf) / delta) + 4.0);
    }
    if (out.h < 0.0) {
        out.h += 360.0;
    }
    return out;
}

Rgb8 hsbToRgb(const HsbColor& hsb) noexcept
{
    const double h = std::fmod(std::fmod(hsb.h, 360.0) + 360.0, 360.0);
    const double s = std::clamp(hsb.s, 0.0, 100.0) / 100.0;
    const double v = std::clamp(hsb.b, 0.0, 100.0) / 100.0;
    const double c = v * s;
    const double x = c * (1.0 - std::abs(std::fmod(h / 60.0, 2.0) - 1.0));
    const double m = v - c;

    double rp = 0.0;
    double gp = 0.0;
    double bp = 0.0;
    if (h < 60.0) {
        rp = c;
        gp = x;
    } else if (h < 120.0) {
        rp = x;
        gp = c;
    } else if (h < 180.0) {
        gp = c;
        bp = x;
    } else if (h < 240.0) {
        gp = x;
        bp = c;
    } else if (h < 300.0) {
        rp = x;
        bp = c;
    } else {
        rp = c;
        bp = x;
    }
    return Rgb8{floatToByte(rp + m), floatToByte(gp + m), floatToByte(bp + m)};
}

CmykColor rgbToCmyk(Rgb8 rgb) noexcept
{
    const double rf = rgb.r / 255.0;
    const double gf = rgb.g / 255.0;
    const double bf = rgb.b / 255.0;
    const double k = 1.0 - std::max({rf, gf, bf});
    if (k >= 1.0 - 1e-6) {
        return CmykColor{0.0, 0.0, 0.0, 100.0};
    }
    const double inv = 1.0 / (1.0 - k);
    return CmykColor{
        std::clamp((1.0 - rf - k) * inv * 100.0, 0.0, 100.0),
        std::clamp((1.0 - gf - k) * inv * 100.0, 0.0, 100.0),
        std::clamp((1.0 - bf - k) * inv * 100.0, 0.0, 100.0),
        std::clamp(k * 100.0, 0.0, 100.0),
    };
}

Rgb8 cmykToRgb(const CmykColor& cmyk) noexcept
{
    const double cf = std::clamp(cmyk.c, 0.0, 100.0) / 100.0;
    const double mf = std::clamp(cmyk.m, 0.0, 100.0) / 100.0;
    const double yf = std::clamp(cmyk.y, 0.0, 100.0) / 100.0;
    const double kf = std::clamp(cmyk.k, 0.0, 100.0) / 100.0;
    return Rgb8{
        floatToByte((1.0 - cf) * (1.0 - kf)),
        floatToByte((1.0 - mf) * (1.0 - kf)),
        floatToByte((1.0 - yf) * (1.0 - kf)),
    };
}

std::array<QPointF, 24> computeColorCardPatchCenters(const std::array<QPointF, 4>& cornersImg)
{
    std::array<QPointF, 24> centers{};
    const std::vector<cv::Point2f> srcQuad = {
        cv::Point2f(0.0f, 0.0f),
        cv::Point2f(static_cast<float>(kCardPhysicalW), 0.0f),
        cv::Point2f(static_cast<float>(kCardPhysicalW), static_cast<float>(kCardPhysicalH)),
        cv::Point2f(0.0f, static_cast<float>(kCardPhysicalH)),
    };
    std::vector<cv::Point2f> dstQuad(4);
    for (int i = 0; i < 4; ++i) {
        dstQuad[static_cast<std::size_t>(i)] = cv::Point2f(
            static_cast<float>(cornersImg[static_cast<std::size_t>(i)].x()),
            static_cast<float>(cornersImg[static_cast<std::size_t>(i)].y()));
    }
    const cv::Mat H = cv::getPerspectiveTransform(srcQuad, dstQuad);
    if (H.empty() || !cv::checkRange(H)) {
        return centers;
    }

    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 6; ++col) {
            const double cx = kCardMargin + col * kCardPitch + kCardPatchSize * 0.5;
            const double cy = kCardMargin + row * kCardPitch + kCardPatchSize * 0.5;
            const double* m0 = H.ptr<double>(0);
            const double* m1 = H.ptr<double>(1);
            const double* m2 = H.ptr<double>(2);
            const double w = m2[0] * cx + m2[1] * cy + m2[2];
            if (std::abs(w) > 1e-9) {
                centers[static_cast<std::size_t>(row * 6 + col)] = QPointF(
                    (m0[0] * cx + m0[1] * cy + m0[2]) / w,
                    (m1[0] * cx + m1[1] * cy + m1[2]) / w);
            }
        }
    }
    return centers;
}

std::array<QPointF, 4> rotateColorCardCorners90Cw(const std::array<QPointF, 4>& cornersImg) noexcept
{
    return {cornersImg[3], cornersImg[0], cornersImg[1], cornersImg[2]};
}

DetectedColorCard detectColorCardMultiStage(
    const QSize& fullImageSize,
    const Rgba8View& overviewView,
    const RegionSampleFn& readFullResRegion,
    const std::optional<QRect>& searchRoiFullRes,
    const AutoCalibProgressFn& onProgress)
{
    DetectedColorCard out;
    const int dispW = fullImageSize.width();
    const int dispH = fullImageSize.height();
    if (dispW <= 0 || dispH <= 0) {
        out.statusMessage = QStringLiteral("当前画布没有有效的图像内容。");
        return out;
    }
    const QRect fullRect(0, 0, dispW, dispH);

    // 情况 1：用户手动框选 ROI，直接在全分辨率局部区域中精确检测
    if (searchRoiFullRes.has_value()) {
        const QRect roi = searchRoiFullRes->intersected(fullRect);
        if (roi.width() < 24 || roi.height() < 24) {
            out.statusMessage = QStringLiteral("框选区域过小，请重新框选包含完整 24 色卡的区域。");
            return out;
        }
        if (onProgress) {
            onProgress(QStringLiteral("正在框选区域内检测 24 色卡…"), 0.18);
        }
        std::vector<std::uint8_t> roiBuf;
        int stride = 0;
        if (!readFullResRegion || !readFullResRegion(roi, roiBuf, stride)) {
            out.statusMessage = QStringLiteral("无法读取框选区域的图像像素。");
            return out;
        }
        const cv::Mat bgr = rgba8ViewToBgrMat(Rgba8View{roiBuf.data(), roi.width(), roi.height(), stride, true});
        double sx = 1.0;
        double sy = 1.0;
        const cv::Mat scaled = resizeToMaxEdge(bgr, 1800, sx, sy);

        std::array<QPointF, 4> localCorners{};
        double conf = 0.0;
        if (detectMcc24InBgr(scaled, localCorners, conf)) {
            for (int i = 0; i < 4; ++i) {
                out.cornersImg[static_cast<std::size_t>(i)] = QPointF(
                    roi.left() + localCorners[static_cast<std::size_t>(i)].x() * sx,
                    roi.top() + localCorners[static_cast<std::size_t>(i)].y() * sy);
            }
            out.patchCentersImg = computeColorCardPatchCenters(out.cornersImg);
            out.found = true;
            out.confidence = conf;
            out.statusMessage = QStringLiteral("已在框选区域成功定位 24 色卡。");
            return out;
        }
        out.statusMessage = QStringLiteral("框选区域内未检测到 24 色卡，请确保框选包含完整的 4×6 色卡黑边框。");
        return out;
    }

    // 情况 2：全画布多阶段自动扫描（Pass 1：缩略全图快检，兼容 1GB+ BigTIFF 零峰值内存）
    if (onProgress) {
        onProgress(QStringLiteral("正在全图自动检测 24 色卡…"), 0.12);
    }
    if (overviewView.isValid()) {
        const cv::Mat ovBgr = rgba8ViewToBgrMat(overviewView);
        double sx = 1.0;
        double sy = 1.0;
        const cv::Mat scaled = resizeToMaxEdge(ovBgr, 2000, sx, sy);
        const double toDispX = (static_cast<double>(dispW) / static_cast<double>(overviewView.width)) * sx;
        const double toDispY = (static_cast<double>(dispH) / static_cast<double>(overviewView.height)) * sy;

        std::array<QPointF, 4> localCorners{};
        double conf = 0.0;
        if (detectMcc24InBgr(scaled, localCorners, conf)) {
            for (int i = 0; i < 4; ++i) {
                out.cornersImg[static_cast<std::size_t>(i)] = QPointF(
                    localCorners[static_cast<std::size_t>(i)].x() * toDispX,
                    localCorners[static_cast<std::size_t>(i)].y() * toDispY);
            }
            out.patchCentersImg = computeColorCardPatchCenters(out.cornersImg);
            out.found = true;
            out.confidence = conf;
            out.statusMessage = QStringLiteral("已自动定位画布中的 24 色卡。");
            return out;
        }
    }

    // Pass 2：超清古画扫描中色卡通常位于四角或四边窄带，逐块高清检索
    if (std::max(dispW, dispH) > 2200 && readFullResRegion) {
        const int cw = std::max(64, static_cast<int>(dispW * 0.40));
        const int ch = std::max(64, static_cast<int>(dispH * 0.40));
        const int bw = std::max(64, static_cast<int>(dispW * 0.30));
        const int bh = std::max(64, static_cast<int>(dispH * 0.30));
        const std::array<QRect, 8> candidates = {
            QRect(0, dispH - ch, cw, ch),          // 左下角
            QRect(dispW - cw, dispH - ch, cw, ch), // 右下角
            QRect(0, 0, cw, ch),                   // 左上角
            QRect(dispW - cw, 0, cw, ch),          // 右上角
            QRect(0, dispH - bh, dispW, bh),       // 底边
            QRect(0, 0, dispW, bh),                // 顶边
            QRect(0, 0, bw, dispH),                // 左边
            QRect(dispW - bw, 0, bw, dispH),       // 右边
        };

        std::vector<std::uint8_t> subBuf;
        for (std::size_t cIdx = 0; cIdx < candidates.size(); ++cIdx) {
            if (onProgress) {
                onProgress(
                    QStringLiteral("全图未直接检出，正在高清扫描画幅边缘 (%1/%2)…")
                        .arg(static_cast<int>(cIdx + 1))
                        .arg(static_cast<int>(candidates.size())),
                    0.15 + 0.20 * (static_cast<double>(cIdx) / static_cast<double>(candidates.size())));
            }
            const QRect roi = candidates[cIdx].intersected(fullRect);
            if (roi.width() < 64 || roi.height() < 64) {
                continue;
            }
            int stride = 0;
            subBuf.clear();
            if (!readFullResRegion(roi, subBuf, stride)) {
                continue;
            }
            const cv::Mat bgr = rgba8ViewToBgrMat(Rgba8View{subBuf.data(), roi.width(), roi.height(), stride, true});
            double sx = 1.0;
            double sy = 1.0;
            const cv::Mat scaled = resizeToMaxEdge(bgr, 1600, sx, sy);

            std::array<QPointF, 4> localCorners{};
            double conf = 0.0;
            if (detectMcc24InBgr(scaled, localCorners, conf)) {
                for (int i = 0; i < 4; ++i) {
                    out.cornersImg[static_cast<std::size_t>(i)] = QPointF(
                        roi.left() + localCorners[static_cast<std::size_t>(i)].x() * sx,
                        roi.top() + localCorners[static_cast<std::size_t>(i)].y() * sy);
                }
                out.patchCentersImg = computeColorCardPatchCenters(out.cornersImg);
                out.found = true;
                out.confidence = conf;
                out.statusMessage = QStringLiteral("已在画幅边缘高清区域定位 24 色卡。");
                return out;
            }
        }
    }

    out.statusMessage = QStringLiteral("未自动检测到 24 色卡。请点击「框选色卡区域」框出完整色卡，或使用「从参考色卡图校色…」。");
    return out;
}

AutoColorCalibrationResult calibrateFromColorCardCorners(
    const QSize& fullImageSize,
    const RegionSampleFn& readFullResRegion,
    const std::array<QPointF, 4>& cornersFullRes,
    const AutoColorCalibrationOptions& options,
    const AutoCalibProgressFn& onProgress)
{
    AutoColorCalibrationResult result;
    result.detection.found = true;
    result.detection.cornersImg = cornersFullRes;
    result.detection.confidence = 1.0;

    if (onProgress) {
        onProgress(QStringLiteral("正在高清采样 24 个色块…"), 0.35);
    }

    std::array<std::array<double, 3>, 24> measuredRgb01{};
    std::array<QPointF, 24> patchCenters{};
    std::array<bool, 24> saturatedFlags{};
    if (!samplePatchesFromRegionReader(
            fullImageSize,
            readFullResRegion,
            cornersFullRes,
            measuredRgb01,
            patchCenters,
            saturatedFlags,
            result.errorMessage)) {
        return result;
    }
    result.detection.patchCentersImg = patchCenters;

    if (onProgress) {
        onProgress(QStringLiteral("正在拟合 OpenCV CCM 模型与 3D LUT…"), 0.65);
    }

    const auto& specs = colorCardReferenceSpecs(options.standard);
    QString methodUsed;
    if (!fitOpenCvCcmToLut(
            measuredRgb01,
            specs,
            saturatedFlags,
            options,
            result.lut.lutRgbData,
            methodUsed,
            result.warningMessage,
            result.errorMessage)) {
        return result;
    }

    if (onProgress) {
        onProgress(QStringLiteral("正在评估 24 色块 CIE ΔE2000 精度…"), 0.90);
    }

    double sumDeBefore = 0.0;
    double sumDeAfter = 0.0;
    double maxDeBefore = 0.0;
    double maxDeAfter = 0.0;
    double sumGrayBefore = 0.0;
    double sumGrayAfter = 0.0;

    for (std::size_t i = 0; i < 24; ++i) {
        const auto& m = measuredRgb01[i];
        const auto& spec = specs[i];
        float cr = static_cast<float>(m[0]);
        float cg = static_cast<float>(m[1]);
        float cb = static_cast<float>(m[2]);
        evaluateAutoColorLut3D(result.lut, cr, cg, cb);

        const auto measuredLab = srgbToLabD50(m[0], m[1], m[2]);
        const auto correctedLab = srgbToLabD50(cr, cg, cb);
        const double deBefore = computeCiede2000(measuredLab, spec.refLabD50);
        const double deAfter = computeCiede2000(correctedLab, spec.refLabD50);

        ColorCardPatchSample& ps = result.patches[i];
        ps.index = static_cast<int>(i + 1);
        ps.centerImg = patchCenters[i];
        ps.measuredRgb = Rgb8{floatToByte(m[0]), floatToByte(m[1]), floatToByte(m[2])};
        ps.correctedRgb = Rgb8{floatToByte(cr), floatToByte(cg), floatToByte(cb)};
        ps.referenceRgb = spec.refSrgb;
        ps.deltaEBefore = deBefore;
        ps.deltaEAfter = deAfter;
        ps.saturated = saturatedFlags[i];

        sumDeBefore += deBefore;
        sumDeAfter += deAfter;
        maxDeBefore = std::max(maxDeBefore, deBefore);
        maxDeAfter = std::max(maxDeAfter, deAfter);
        if (i >= 18) {
            sumGrayBefore += deBefore;
            sumGrayAfter += deAfter;
        }
    }

    result.meanDeltaEBefore = sumDeBefore / 24.0;
    result.meanDeltaEAfter = sumDeAfter / 24.0;
    result.maxDeltaEBefore = maxDeBefore;
    result.maxDeltaEAfter = maxDeAfter;
    result.grayBalanceErrorBefore = sumGrayBefore / 6.0;
    result.grayBalanceErrorAfter = sumGrayAfter / 6.0;

    result.lut.cardStandardName = colorCardStandardName(options.standard);
    result.lut.modelMethodName = methodUsed;
    result.lut.meanDeltaEBefore = result.meanDeltaEBefore;
    result.lut.meanDeltaEAfter = result.meanDeltaEAfter;
    result.lut.maxDeltaEAfter = result.maxDeltaEAfter;

    result.detection.statusMessage = QStringLiteral("已识别 24 色卡并应用（可拖拽画布角点微调）。");
    result.success = true;

    if (onProgress) {
        onProgress(QStringLiteral("完成"), 1.0);
    }
    return result;
}

AutoColorCalibrationResult runAutoColorCalibration(
    const QSize& fullImageSize,
    const Rgba8View& overviewView,
    const RegionSampleFn& readFullResRegion,
    const AutoColorCalibrationOptions& options,
    const std::optional<QRect>& searchRoiFullRes,
    const AutoCalibProgressFn& onProgress)
{
    AutoColorCalibrationResult result;
    const DetectedColorCard det = detectColorCardMultiStage(
        fullImageSize, overviewView, readFullResRegion, searchRoiFullRes, onProgress);
    if (!det.found) {
        result.detection = det;
        result.errorMessage = det.statusMessage;
        return result;
    }

    result = calibrateFromColorCardCorners(fullImageSize, readFullResRegion, det.cornersImg, options, onProgress);
    result.detection.confidence = det.confidence;
    if (result.success && !det.statusMessage.isEmpty()) {
        result.detection.statusMessage = det.statusMessage + QStringLiteral("（可拖拽画布角点微调）");
    }
    return result;
}

AutoColorCalibrationResult applyPatchTweaksToCalibrationResult(
    const AutoColorCalibrationResult& baseResult,
    const std::array<Rgb8, 24>& targetCorrectedRgb,
    ColorCardStandard standard)
{
    if (!baseResult.success || !baseResult.lut.isValid()) {
        return baseResult;
    }

    bool anyDelta = false;
    std::array<std::array<double, 3>, 24> anchors{};
    std::array<std::array<double, 3>, 24> deltas{};
    for (std::size_t i = 0; i < 24; ++i) {
        const Rgb8 baseC = baseResult.patches[i].correctedRgb;
        const Rgb8 tgtC = targetCorrectedRgb[i];
        anchors[i] = {baseC.r / 255.0, baseC.g / 255.0, baseC.b / 255.0};
        deltas[i] = {
            (static_cast<int>(tgtC.r) - static_cast<int>(baseC.r)) / 255.0,
            (static_cast<int>(tgtC.g) - static_cast<int>(baseC.g)) / 255.0,
            (static_cast<int>(tgtC.b) - static_cast<int>(baseC.b)) / 255.0,
        };
        if (std::abs(deltas[i][0]) > 1e-6 || std::abs(deltas[i][1]) > 1e-6 || std::abs(deltas[i][2]) > 1e-6) {
            anyDelta = true;
        }
    }
    if (!anyDelta) {
        return baseResult;
    }

    // 求解 24x24 正则化高斯 RBF 方程：(K + lambda * I) * W = Delta
    constexpr double kSigma = 0.22;
    constexpr double kInvTwoSigmaSq = 1.0 / (2.0 * kSigma * kSigma);
    constexpr double kRidge = 1e-3;

    cv::Mat K(24, 24, CV_64FC1);
    cv::Mat rhs(24, 3, CV_64FC1);
    for (int i = 0; i < 24; ++i) {
        const auto& pi = anchors[static_cast<std::size_t>(i)];
        rhs.at<double>(i, 0) = deltas[static_cast<std::size_t>(i)][0];
        rhs.at<double>(i, 1) = deltas[static_cast<std::size_t>(i)][1];
        rhs.at<double>(i, 2) = deltas[static_cast<std::size_t>(i)][2];
        for (int j = 0; j < 24; ++j) {
            const auto& pj = anchors[static_cast<std::size_t>(j)];
            const double dr = pi[0] - pj[0];
            const double dg = pi[1] - pj[1];
            const double db = pi[2] - pj[2];
            double val = std::exp(-(dr * dr + dg * dg + db * db) * kInvTwoSigmaSq);
            if (i == j) {
                val += kRidge;
            }
            K.at<double>(i, j) = val;
        }
    }

    cv::Mat W;
    if (!cv::solve(K, rhs, W, cv::DECOMP_CHOLESKY) && !cv::solve(K, rhs, W, cv::DECOMP_SVD)) {
        return baseResult;
    }

    std::array<std::array<double, 3>, 24> weights{};
    for (int i = 0; i < 24; ++i) {
        weights[static_cast<std::size_t>(i)] = {
            W.at<double>(i, 0),
            W.at<double>(i, 1),
            W.at<double>(i, 2),
        };
    }

    AutoColorCalibrationResult out = baseResult;
    const std::vector<float>& srcLut = baseResult.lut.lutRgbData;
    std::vector<float>& dstLut = out.lut.lutRgbData;
    dstLut.resize(AutoColorLut3D::kExpectedFloatCount);

    constexpr int kTotalVoxels = AutoColorLut3D::kGridSize * AutoColorLut3D::kGridSize * AutoColorLut3D::kGridSize;
    auto warpRange = [&](int v0, int v1) {
        for (int v = v0; v < v1; ++v) {
            const std::size_t idx = static_cast<std::size_t>(v) * 3U;
            const double r = static_cast<double>(srcLut[idx + 0]);
            const double g = static_cast<double>(srcLut[idx + 1]);
            const double b = static_cast<double>(srcLut[idx + 2]);
            double addR = 0.0;
            double addG = 0.0;
            double addB = 0.0;
            for (std::size_t j = 0; j < 24; ++j) {
                const double dr = r - anchors[j][0];
                const double dg = g - anchors[j][1];
                const double db = b - anchors[j][2];
                const double k = std::exp(-(dr * dr + dg * dg + db * db) * kInvTwoSigmaSq);
                addR += k * weights[j][0];
                addG += k * weights[j][1];
                addB += k * weights[j][2];
            }
            dstLut[idx + 0] = static_cast<float>(clamp01d(r + addR));
            dstLut[idx + 1] = static_cast<float>(clamp01d(g + addG));
            dstLut[idx + 2] = static_cast<float>(clamp01d(b + addB));
        }
    };

    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    if (hwThreads > 1) {
        const std::size_t workers = std::min<std::size_t>(hwThreads, 8);
        const int chunk = (kTotalVoxels + static_cast<int>(workers) - 1) / static_cast<int>(workers);
        std::vector<std::thread> pool;
        pool.reserve(workers);
        for (std::size_t t = 0; t < workers; ++t) {
            const int b = static_cast<int>(t) * chunk;
            const int e = std::min(kTotalVoxels, b + chunk);
            if (b < e) {
                pool.emplace_back(warpRange, b, e);
            }
        }
        for (auto& th : pool) {
            th.join();
        }
    } else {
        warpRange(0, kTotalVoxels);
    }

    // 经更新后的 3D LUT 精确重算 24 色块色差，确保 UI 读数与画布渲染完全一致
    const auto& specs = colorCardReferenceSpecs(standard);
    double sumDeAfter = 0.0;
    double maxDeAfter = 0.0;
    double sumGrayAfter = 0.0;
    for (std::size_t i = 0; i < 24; ++i) {
        const Rgb8 m = out.patches[i].measuredRgb;
        float cr = m.r / 255.0f;
        float cg = m.g / 255.0f;
        float cb = m.b / 255.0f;
        evaluateAutoColorLut3D(out.lut, cr, cg, cb);
        const auto correctedLab = srgbToLabD50(cr, cg, cb);
        const double deAfter = computeCiede2000(correctedLab, specs[i].refLabD50);

        out.patches[i].correctedRgb = Rgb8{floatToByte(cr), floatToByte(cg), floatToByte(cb)};
        out.patches[i].deltaEAfter = deAfter;
        sumDeAfter += deAfter;
        maxDeAfter = std::max(maxDeAfter, deAfter);
        if (i >= 18) {
            sumGrayAfter += deAfter;
        }
    }

    out.meanDeltaEAfter = sumDeAfter / 24.0;
    out.maxDeltaEAfter = maxDeAfter;
    out.grayBalanceErrorAfter = sumGrayAfter / 6.0;
    out.lut.meanDeltaEAfter = out.meanDeltaEAfter;
    out.lut.maxDeltaEAfter = out.maxDeltaEAfter;
    return out;
}

void evaluateAutoColorLut3D(const AutoColorLut3D& lut, float& r, float& g, float& b) noexcept
{
    if (!lut.isValid()) {
        return;
    }
    constexpr int N = AutoColorLut3D::kGridSize;
    constexpr float kMaxIdx = static_cast<float>(N - 1);
    const float rf = clamp01f(r) * kMaxIdx;
    const float gf = clamp01f(g) * kMaxIdx;
    const float bf = clamp01f(b) * kMaxIdx;

    const int r0 = std::clamp(static_cast<int>(rf), 0, N - 1);
    const int g0 = std::clamp(static_cast<int>(gf), 0, N - 1);
    const int b0 = std::clamp(static_cast<int>(bf), 0, N - 1);
    const int r1 = std::min(r0 + 1, N - 1);
    const int g1 = std::min(g0 + 1, N - 1);
    const int b1 = std::min(b0 + 1, N - 1);

    const float fr = rf - static_cast<float>(r0);
    const float fg = gf - static_cast<float>(g0);
    const float fb = bf - static_cast<float>(b0);

    const float* data = lut.lutRgbData.data();
    const std::size_t off000 = (static_cast<std::size_t>(b0) * N * N + static_cast<std::size_t>(g0) * N + static_cast<std::size_t>(r0)) * 3U;
    const std::size_t off100 = (static_cast<std::size_t>(b0) * N * N + static_cast<std::size_t>(g0) * N + static_cast<std::size_t>(r1)) * 3U;
    const std::size_t off010 = (static_cast<std::size_t>(b0) * N * N + static_cast<std::size_t>(g1) * N + static_cast<std::size_t>(r0)) * 3U;
    const std::size_t off110 = (static_cast<std::size_t>(b0) * N * N + static_cast<std::size_t>(g1) * N + static_cast<std::size_t>(r1)) * 3U;
    const std::size_t off001 = (static_cast<std::size_t>(b1) * N * N + static_cast<std::size_t>(g0) * N + static_cast<std::size_t>(r0)) * 3U;
    const std::size_t off101 = (static_cast<std::size_t>(b1) * N * N + static_cast<std::size_t>(g0) * N + static_cast<std::size_t>(r1)) * 3U;
    const std::size_t off011 = (static_cast<std::size_t>(b1) * N * N + static_cast<std::size_t>(g1) * N + static_cast<std::size_t>(r0)) * 3U;
    const std::size_t off111 = (static_cast<std::size_t>(b1) * N * N + static_cast<std::size_t>(g1) * N + static_cast<std::size_t>(r1)) * 3U;

    auto trilinear = [&](std::size_t ch) noexcept -> float {
        const float c00 = data[off000 + ch] + (data[off100 + ch] - data[off000 + ch]) * fr;
        const float c10 = data[off010 + ch] + (data[off110 + ch] - data[off010 + ch]) * fr;
        const float c01 = data[off001 + ch] + (data[off101 + ch] - data[off001 + ch]) * fr;
        const float c11 = data[off011 + ch] + (data[off111 + ch] - data[off011 + ch]) * fr;
        const float c0 = c00 + (c10 - c00) * fg;
        const float c1 = c01 + (c11 - c01) * fg;
        return clamp01f(c0 + (c1 - c0) * fb);
    };

    r = trilinear(0);
    g = trilinear(1);
    b = trilinear(2);
}

void applyAutoColorLutToRgba8Premul(
    std::uint8_t* rgba8Premul,
    int width,
    int height,
    int strideBytes,
    const AutoColorLut3D& lut,
    float strength01)
{
    if (!rgba8Premul || width <= 0 || height <= 0 || strideBytes < width * 4 || !lut.isValid()) {
        return;
    }
    const float strength = clamp01f(strength01);
    if (strength <= 1e-5f) {
        return;
    }

    auto processRows = [&](int yBegin, int yEnd) {
        constexpr float kInv255 = 1.0f / 255.0f;
        const bool partial = (strength < 0.9999f);
        const float invStrength = 1.0f - strength;

        for (int y = yBegin; y < yEnd; ++y) {
            std::uint8_t* row = rgba8Premul + static_cast<std::ptrdiff_t>(y) * strideBytes;
            for (int x = 0; x < width; ++x) {
                std::uint8_t* px = row + static_cast<std::ptrdiff_t>(x) * 4;
                const std::uint8_t a = px[3];
                if (a == 0) {
                    continue;
                }
                float sr = 0.0f;
                float sg = 0.0f;
                float sb = 0.0f;
                if (a == 255) {
                    sr = static_cast<float>(px[0]) * kInv255;
                    sg = static_cast<float>(px[1]) * kInv255;
                    sb = static_cast<float>(px[2]) * kInv255;
                } else {
                    const float invA = 1.0f / static_cast<float>(a);
                    sr = clamp01f(static_cast<float>(px[0]) * invA);
                    sg = clamp01f(static_cast<float>(px[1]) * invA);
                    sb = clamp01f(static_cast<float>(px[2]) * invA);
                }

                float nr = sr;
                float ng = sg;
                float nb = sb;
                evaluateAutoColorLut3D(lut, nr, ng, nb);

                if (partial) {
                    nr = sr * invStrength + nr * strength;
                    ng = sg * invStrength + ng * strength;
                    nb = sb * invStrength + nb * strength;
                }

                if (a == 255) {
                    px[0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(nr * 255.0f)), 0, 255));
                    px[1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(ng * 255.0f)), 0, 255));
                    px[2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(nb * 255.0f)), 0, 255));
                } else {
                    const float af = static_cast<float>(a);
                    px[0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(nr * af)), 0, static_cast<int>(a)));
                    px[1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(ng * af)), 0, static_cast<int>(a)));
                    px[2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(nb * af)), 0, static_cast<int>(a)));
                }
            }
        }
    };

    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    if (pixelCount >= 65536U && height >= 32 && hwThreads > 1) {
        const std::size_t workerCount = std::min<std::size_t>(hwThreads, static_cast<std::size_t>(height / 16));
        const int chunk = (height + static_cast<int>(workerCount) - 1) / static_cast<int>(workerCount);
        std::vector<std::thread> workers;
        workers.reserve(workerCount);
        for (std::size_t w = 0; w < workerCount; ++w) {
            const int yb = static_cast<int>(w) * chunk;
            const int ye = std::min(height, yb + chunk);
            if (yb < ye) {
                workers.emplace_back(processRows, yb, ye);
            }
        }
        for (auto& t : workers) {
            t.join();
        }
    } else {
        processRows(0, height);
    }
}

void renderSyntheticColorCardRgba8Premul(
    std::uint8_t* rgba8Premul,
    int width,
    int height,
    int strideBytes,
    const QRect& cardBounds,
    ColorCardStandard standard)
{
    if (!rgba8Premul || width <= 0 || height <= 0 || strideBytes < width * 4 || cardBounds.isEmpty()) {
        return;
    }

    auto fillRect = [&](int x0, int y0, int x1, int y1, Rgb8 c) {
        const int cx0 = std::clamp(x0, 0, width);
        const int cy0 = std::clamp(y0, 0, height);
        const int cx1 = std::clamp(x1, cx0, width);
        const int cy1 = std::clamp(y1, cy0, height);
        for (int y = cy0; y < cy1; ++y) {
            std::uint8_t* row = rgba8Premul + static_cast<std::ptrdiff_t>(y) * strideBytes;
            for (int x = cx0; x < cx1; ++x) {
                row[x * 4 + 0] = c.r;
                row[x * 4 + 1] = c.g;
                row[x * 4 + 2] = c.b;
                row[x * 4 + 3] = 255;
            }
        }
    };

    const double scale = std::min(
        static_cast<double>(cardBounds.width()) / kCardPhysicalW,
        static_cast<double>(cardBounds.height()) / kCardPhysicalH);
    const double cardW = kCardPhysicalW * scale;
    const double cardH = kCardPhysicalH * scale;
    const double left = cardBounds.left() + (cardBounds.width() - cardW) * 0.5;
    const double top = cardBounds.top() + (cardBounds.height() - cardH) * 0.5;

    // 哑光黑塑料边框
    fillRect(
        static_cast<int>(std::floor(left)),
        static_cast<int>(std::floor(top)),
        static_cast<int>(std::ceil(left + cardW)),
        static_cast<int>(std::ceil(top + cardH)),
        Rgb8{24, 24, 24});

    const auto& specs = colorCardReferenceSpecs(standard);
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 6; ++col) {
            const double px = left + (kCardMargin + col * kCardPitch) * scale;
            const double py = top + (kCardMargin + row * kCardPitch) * scale;
            const double ps = kCardPatchSize * scale;
            fillRect(
                static_cast<int>(std::lround(px)),
                static_cast<int>(std::lround(py)),
                static_cast<int>(std::lround(px + ps)),
                static_cast<int>(std::lround(py + ps)),
                specs[static_cast<std::size_t>(row * 6 + col)].refSrgb);
        }
    }
}

} // namespace yh::algo
