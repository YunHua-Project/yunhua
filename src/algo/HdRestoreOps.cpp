#include "algo/HdRestoreOps.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace yh::algo {

namespace {

constexpr double kPi = 3.14159265358979323846;

cv::Mat premulRgbaToGray32F(const std::uint8_t* rgba8Premul, int w, int h)
{
    cv::Mat gray(h, w, CV_32FC1);
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* sRow = rgba8Premul + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4U;
        float* dRow = gray.ptr<float>(y);
        for (int x = 0; x < w; ++x) {
            const std::uint8_t a = sRow[x * 4 + 3];
            if (a == 0) {
                dRow[x] = 240.0f;
            } else if (a == 255) {
                dRow[x] = 0.299f * sRow[x * 4 + 0] + 0.587f * sRow[x * 4 + 1] + 0.114f * sRow[x * 4 + 2];
            } else {
                const float invA = 255.0f / static_cast<float>(a);
                const float r = std::min(255.0f, sRow[x * 4 + 0] * invA);
                const float g = std::min(255.0f, sRow[x * 4 + 1] * invA);
                const float b = std::min(255.0f, sRow[x * 4 + 2] * invA);
                dRow[x] = 0.299f * r + 0.587f * g + 0.114f * b;
            }
        }
    }
    return gray;
}

} // namespace

QSize computeHdRestoreTargetSize(const QSize& sourceSize, HdTargetResolution preset) noexcept
{
    const int rawW = std::max(1, sourceSize.width());
    const int rawH = std::max(1, sourceSize.height());
    double w = static_cast<double>(rawW);
    double h = static_cast<double>(rawH);
    const double rawRatio = w / h;

    constexpr std::int64_t kSeedreamMinPixels = 921600LL;
    constexpr std::int64_t kSeedreamMaxPixels = 8294400LL; // 3K (2880 x 2880)
    constexpr double kArea2K = 4194304.0;                  // 2048 x 2048
    constexpr double kArea3K = 8294400.0;                  // 2880 x 2880

    if (rawRatio > 16.0) {
        w = h * 16.0;
    } else if (rawRatio < (1.0 / 16.0)) {
        h = w * 16.0;
    }

    const double rawArea = w * h;
    double targetArea = rawArea;
    if (preset == HdTargetResolution::Res2K) {
        targetArea = kArea2K;
    } else if (preset == HdTargetResolution::Res3K) {
        targetArea = kArea3K;
    } else {
        targetArea = std::clamp(rawArea, 1048576.0, kArea3K);
    }

    const double scale = std::sqrt(targetArea / std::max(1.0, rawArea));
    int aw = std::max(64, static_cast<int>(std::lround((w * scale) / 16.0)) * 16);
    int ah = std::max(64, static_cast<int>(std::lround((h * scale) / 16.0)) * 16);

    while (static_cast<std::int64_t>(aw) * static_cast<std::int64_t>(ah) < kSeedreamMinPixels) {
        if (aw <= ah) {
            aw += 16;
        } else {
            ah += 16;
        }
    }
    while (static_cast<std::int64_t>(aw) * static_cast<std::int64_t>(ah) > kSeedreamMaxPixels && aw > 64 && ah > 64) {
        if (aw >= ah) {
            aw -= 16;
        } else {
            ah -= 16;
        }
    }
    return QSize(aw, ah);
}

bool alignHdRestoredFullImage(
    const std::uint8_t* refRgba8Premul,
    std::uint8_t* hdRgba8Premul,
    int w,
    int h,
    double* outShiftX,
    double* outShiftY)
{
    if (outShiftX) {
        *outShiftX = 0.0;
    }
    if (outShiftY) {
        *outShiftY = 0.0;
    }
    if (!refRgba8Premul || !hdRgba8Premul || w < 32 || h < 32) {
        return false;
    }

    const int maxDim = std::max(w, h);
    constexpr int kRegMaxEdge = 1024;
    const double regScale = (maxDim > kRegMaxEdge) ? (static_cast<double>(kRegMaxEdge) / static_cast<double>(maxDim)) : 1.0;
    const int rw = std::max(32, static_cast<int>(std::lround(w * regScale)));
    const int rh = std::max(32, static_cast<int>(std::lround(h * regScale)));

    cv::Mat refGray = premulRgbaToGray32F(refRgba8Premul, w, h);
    cv::Mat hdGray = premulRgbaToGray32F(hdRgba8Premul, w, h);

    cv::Mat refSmall;
    cv::Mat hdSmall;
    if (rw != w || rh != h) {
        cv::resize(refGray, refSmall, cv::Size(rw, rh), 0, 0, cv::INTER_AREA);
        cv::resize(hdGray, hdSmall, cv::Size(rw, rh), 0, 0, cv::INTER_AREA);
    } else {
        refSmall = refGray;
        hdSmall = hdGray;
    }

    // 使用 Sobel 梯度幅值替代原始亮度，对亮度/曝光变化完全免疫，精准锁定墨线与文字轮廓平移
    auto buildGrad = [](const cv::Mat& g) {
        cv::Mat gx, gy, mag;
        cv::Sobel(g, gx, CV_32F, 1, 0, 3);
        cv::Sobel(g, gy, CV_32F, 0, 1, 3);
        cv::magnitude(gx, gy, mag);
        return mag;
    };
    const cv::Mat refGrad = buildGrad(refSmall);
    const cv::Mat hdGrad = buildGrad(hdSmall);

    cv::Mat hann;
    cv::createHanningWindow(hann, cv::Size(rw, rh), CV_32F);

    double response = 0.0;
    // cv::phaseCorrelate(src1, src2) 返回 src2 相对 src1 的位移 (dx, dy)
    // 即 hd 需要平移 (-dx, -dy) 才能对齐到 ref
    const cv::Point2d shiftSmall = cv::phaseCorrelate(refGrad, hdGrad, hann, &response);
    if (response < 0.08) {
        return false;
    }

    const double dx = -shiftSmall.x / regScale;
    const double dy = -shiftSmall.y / regScale;
    const double mag = std::hypot(dx, dy);
    const double maxAllowedShift = std::clamp(static_cast<double>(std::min(w, h)) * 0.025, 4.0, 20.0);
    if (mag < 0.25 || mag > maxAllowedShift) {
        return false;
    }

    // 二次校验：验证平移后梯度误差确实下降，杜绝低纹理纯色画面误配准
    cv::Mat warpSmallAff(2, 3, CV_64FC1, cv::Scalar(0.0));
    warpSmallAff.at<double>(0, 0) = 1.0;
    warpSmallAff.at<double>(1, 1) = 1.0;
    warpSmallAff.at<double>(0, 2) = -shiftSmall.x;
    warpSmallAff.at<double>(1, 2) = -shiftSmall.y;
    cv::Mat warpedHdGrad;
    cv::warpAffine(hdGrad, warpedHdGrad, warpSmallAff, hdGrad.size(), cv::INTER_LINEAR, cv::BORDER_REPLICATE);

    const int marginX = std::max(4, rw / 12);
    const int marginY = std::max(4, rh / 12);
    const cv::Rect inner(marginX, marginY, std::max(1, rw - 2 * marginX), std::max(1, rh - 2 * marginY));
    const double errBefore = cv::mean(cv::abs(refGrad(inner) - hdGrad(inner)))[0];
    const double errAfter = cv::mean(cv::abs(refGrad(inner) - warpedHdGrad(inner)))[0];
    if (errAfter >= errBefore * 0.995) {
        return false;
    }

    cv::Mat hdMat(h, w, CV_8UC4, hdRgba8Premul);
    cv::Mat aligned(h, w, CV_8UC4);
    cv::Mat fullAff(2, 3, CV_64FC1, cv::Scalar(0.0));
    fullAff.at<double>(0, 0) = 1.0;
    fullAff.at<double>(1, 1) = 1.0;
    fullAff.at<double>(0, 2) = dx;
    fullAff.at<double>(1, 2) = dy;
    cv::warpAffine(hdMat, aligned, fullAff, cv::Size(w, h), cv::INTER_CUBIC, cv::BORDER_REPLICATE);

    // 严格维持预乘不变量 R,G,B <= A
    for (int y = 0; y < h; ++y) {
        std::uint8_t* dstRow = hdRgba8Premul + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4U;
        const std::uint8_t* srcRow = aligned.ptr<std::uint8_t>(y);
        for (int x = 0; x < w; ++x) {
            const std::uint8_t a = srcRow[x * 4 + 3];
            dstRow[x * 4 + 0] = std::min(srcRow[x * 4 + 0], a);
            dstRow[x * 4 + 1] = std::min(srcRow[x * 4 + 1], a);
            dstRow[x * 4 + 2] = std::min(srcRow[x * 4 + 2], a);
            dstRow[x * 4 + 3] = a;
        }
    }

    if (outShiftX) {
        *outShiftX = dx;
    }
    if (outShiftY) {
        *outShiftY = dy;
    }
    return true;
}

namespace {

// 极速单通道引导滤波（以高清图亮度 L_hd 为引导，将原画精确色度 a*, b* 严丝合缝贴合到高清锐利边缘上，零溢色、零发灰）
cv::Mat fastGuidedFilter1Ch(const cv::Mat& guide32F, const cv::Mat& src32F, int radius, float eps)
{
    const int w = guide32F.cols;
    const int h = guide32F.rows;
    const int sub = (std::max(w, h) > 1024 && radius >= 4) ? 2 : 1;
    const int sw = std::max(1, w / sub);
    const int sh = std::max(1, h / sub);
    const int sr = std::max(1, radius / sub);
    const cv::Size ksize(sr * 2 + 1, sr * 2 + 1);

    cv::Mat gS, pS;
    if (sub > 1) {
        cv::resize(guide32F, gS, cv::Size(sw, sh), 0, 0, cv::INTER_AREA);
        cv::resize(src32F, pS, cv::Size(sw, sh), 0, 0, cv::INTER_AREA);
    } else {
        gS = guide32F;
        pS = src32F;
    }

    auto boxMean = [&](const cv::Mat& m) {
        cv::Mat out;
        cv::boxFilter(m, out, CV_32F, ksize, cv::Point(-1, -1), true, cv::BORDER_REFLECT_101);
        return out;
    };

    const cv::Mat meanG = boxMean(gS);
    const cv::Mat meanP = boxMean(pS);
    const cv::Mat corrGG = boxMean(gS.mul(gS));
    const cv::Mat corrGP = boxMean(gS.mul(pS));

    const cv::Mat varG = corrGG - meanG.mul(meanG);
    const cv::Mat covGP = corrGP - meanG.mul(meanP);

    cv::Mat a = covGP / (varG + eps);
    cv::Mat b = meanP - a.mul(meanG);

    cv::Mat meanA = boxMean(a);
    cv::Mat meanB = boxMean(b);
    if (sub > 1) {
        cv::resize(meanA, meanA, cv::Size(w, h), 0, 0, cv::INTER_LINEAR);
        cv::resize(meanB, meanB, cv::Size(w, h), 0, 0, cv::INTER_LINEAR);
    }
    return meanA.mul(guide32F) + meanB;
}

} // namespace

bool anchorHdLowFreqToneToOriginal(
    const std::uint8_t* origRgba8Premul,
    std::uint8_t* hdRgba8Premul,
    int w,
    int h,
    float strength01)
{
    const float clampedStrength = std::clamp(strength01, 0.0f, 1.0f);
    if (!origRgba8Premul || !hdRgba8Premul || w < 16 || h < 16 || clampedStrength <= 1e-4f) {
        return false;
    }

    // 专业级「亮度曲线还原 + L_hd 引导色度保真」算法：
    // 1) 亮度 L：基于单调平滑分位点曲线（严格保序，绝不反转细节或抬灰暗部），将 AI 压扁的黑白反差与高光/黑位拉回原画通透度；
    // 2) 色度 a*, b*：以高清图清晰亮度 L_hd 为引导图做边缘保持引导滤波，将原画局部真实色彩（纯白祥云、鲜红底色、湛蓝衣纹或古画包浆）
    //    精准映射回高清边缘，彻底根除“像涂了一层泛黄灰蒙版”的观感，同时 100% 保留 Seedream 5.5 的超清高频细节！
    auto extractStraightRgb8 = [&](const std::uint8_t* srcPremul) {
        cv::Mat rgb(h, w, CV_8UC3);
        for (int y = 0; y < h; ++y) {
            const std::uint8_t* row = srcPremul + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4U;
            cv::Vec3b* dRow = rgb.ptr<cv::Vec3b>(y);
            for (int x = 0; x < w; ++x) {
                const std::uint8_t a = row[x * 4 + 3];
                if (a == 255) {
                    dRow[x] = cv::Vec3b(row[x * 4 + 0], row[x * 4 + 1], row[x * 4 + 2]);
                } else if (a == 0) {
                    dRow[x] = cv::Vec3b(0, 0, 0);
                } else {
                    const float invA = 255.0f / static_cast<float>(a);
                    dRow[x] = cv::Vec3b(
                        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(row[x * 4 + 0] * invA)), 0, 255)),
                        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(row[x * 4 + 1] * invA)), 0, 255)),
                        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(row[x * 4 + 2] * invA)), 0, 255)));
                }
            }
        }
        return rgb;
    };

    cv::Mat origRgb8 = extractStraightRgb8(origRgba8Premul);
    cv::Mat hdRgb8 = extractStraightRgb8(hdRgba8Premul);

    cv::Mat origRgb32F, hdRgb32F;
    origRgb8.convertTo(origRgb32F, CV_32FC3, 1.0 / 255.0);
    hdRgb8.convertTo(hdRgb32F, CV_32FC3, 1.0 / 255.0);

    cv::Mat origLab, hdLab;
    cv::cvtColor(origRgb32F, origLab, cv::COLOR_RGB2Lab);
    cv::cvtColor(hdRgb32F, hdLab, cv::COLOR_RGB2Lab);

    std::vector<cv::Mat> origCh(3);
    std::vector<cv::Mat> hdCh(3);
    cv::split(origLab, origCh);
    cv::split(hdLab, hdCh);

    // 1. 构建 256 级亮度 L 单调 CDF 匹配查找表（恢复被压扁的纯白高光与深黑暗部，且带斜率保护防断层）
    constexpr int kBins = 256;
    std::uint64_t histOrig[kBins] = {};
    std::uint64_t histHd[kBins] = {};
    std::uint64_t validCount = 0;

    const int strideSample = (std::max(w, h) > 1024) ? 2 : 1;
    for (int y = 0; y < h; y += strideSample) {
        const std::uint8_t* origRow = origRgba8Premul + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4U;
        const float* oL = origCh[0].ptr<float>(y);
        const float* hL = hdCh[0].ptr<float>(y);
        for (int x = 0; x < w; x += strideSample) {
            if (origRow[x * 4 + 3] < 200) {
                continue;
            }
            const int bo = std::clamp(static_cast<int>(std::lround(oL[x] * 2.55f)), 0, 255);
            const int bh = std::clamp(static_cast<int>(std::lround(hL[x] * 2.55f)), 0, 255);
            ++histOrig[bo];
            ++histHd[bh];
            ++validCount;
        }
    }
    if (validCount < 64) {
        return false;
    }

    // 对直方图做轻度高斯平滑 + 极小均匀正则先验（经典 Smoothed Histogram Specification），
    // 彻底避免纯色/高反差画面（如宣纸黑字、重彩门神）出现空箱悬崖与跳变，同时严格保序单调！
    auto buildSmoothCdf = [&](const std::uint64_t rawHist[kBins], float outCdf[kBins]) {
        float smoothed[kBins] = {};
        const float regFloor = (static_cast<float>(validCount) * 0.005f) / static_cast<float>(kBins);
        double total = 0.0;
        for (int i = 0; i < kBins; ++i) {
            double s = 0.0;
            double ws = 0.0;
            for (int k = -6; k <= 6; ++k) {
                const int idx = std::clamp(i + k, 0, kBins - 1);
                const double wt = std::exp(-static_cast<double>(k * k) / 10.0);
                s += static_cast<double>(rawHist[idx]) * wt;
                ws += wt;
            }
            smoothed[i] = static_cast<float>(s / ws) + regFloor;
            total += static_cast<double>(smoothed[i]);
        }
        double acc = 0.0;
        for (int i = 0; i < kBins; ++i) {
            acc += static_cast<double>(smoothed[i]);
            outCdf[i] = static_cast<float>(acc / std::max(1e-9, total));
        }
        outCdf[kBins - 1] = 1.0f;
    };

    float cdfOrig[kBins];
    float cdfHd[kBins];
    buildSmoothCdf(histOrig, cdfOrig);
    buildSmoothCdf(histHd, cdfHd);

    // 反转平滑严格单调 CDF 构造亮度映射表（取箱中心概率防半箱偏置）
    float lutL[kBins];
    int j = 0;
    for (int i = 0; i < kBins; ++i) {
        const float prevH = (i > 0) ? cdfHd[i - 1] : 0.0f;
        const float p = 0.5f * (prevH + cdfHd[i]);
        while (j < kBins - 1 && cdfOrig[j] < p) {
            ++j;
        }
        const float prevO = (j > 0) ? cdfOrig[j - 1] : 0.0f;
        float mapped = static_cast<float>(j);
        if (cdfOrig[j] > prevO + 1e-7f) {
            const float frac = std::clamp((p - prevO) / (cdfOrig[j] - prevO), 0.0f, 1.0f);
            mapped = (j > 0 ? static_cast<float>(j - 1) : 0.0f) + frac;
        }
        const float smoothTarget = mapped / 2.55f;
        const float origBinL = static_cast<float>(i) / 2.55f;
        lutL[i] = std::clamp(origBinL * (1.0f - clampedStrength) + smoothTarget * clampedStrength, 0.0f, 100.0f);
    }

    // 2. 以高清图亮度 L_hd/100 为边缘引导，将原画局部精准色度 a*, b* 无溢色贴合到高清边缘
    cv::Mat guideL = hdCh[0] * (1.0f / 100.0f);
    const int chromaRadius = std::clamp(std::min(w, h) / 96, 3, 10);
    const cv::Mat guidedA = fastGuidedFilter1Ch(guideL, origCh[1], chromaRadius, 0.002f);
    const cv::Mat guidedB = fastGuidedFilter1Ch(guideL, origCh[2], chromaRadius, 0.002f);

    // 3. 合成最终 Lab 并转回预乘 RGBA8（暗部零抬亮保护）
    cv::Mat outLab(h, w, CV_32FC3);
    for (int y = 0; y < h; ++y) {
        const float* oL = origCh[0].ptr<float>(y);
        const float* hL = hdCh[0].ptr<float>(y);
        const float* hA = hdCh[1].ptr<float>(y);
        const float* hB = hdCh[2].ptr<float>(y);
        const float* gA = guidedA.ptr<float>(y);
        const float* gB = guidedB.ptr<float>(y);
        cv::Vec3f* dRow = outLab.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x) {
            const float pos = std::clamp(hL[x] * 2.55f, 0.0f, 255.0f);
            const int i0 = std::min(254, static_cast<int>(std::floor(pos)));
            const float frac = pos - static_cast<float>(i0);
            float newL = lutL[i0] * (1.0f - frac) + lutL[i0 + 1] * frac;

            // 暗部保护：原图极暗处（黑发/黑胡须/深墨线）禁止被正向抬灰
            if (oL[x] < 28.0f && newL > hL[x]) {
                newL = hL[x];
            }

            const float newA = hA[x] * (1.0f - clampedStrength) + gA[x] * clampedStrength;
            const float newB = hB[x] * (1.0f - clampedStrength) + gB[x] * clampedStrength;
            dRow[x][0] = std::clamp(newL, 0.0f, 100.0f);
            dRow[x][1] = std::clamp(newA, -127.0f, 127.0f);
            dRow[x][2] = std::clamp(newB, -127.0f, 127.0f);
        }
    }

    cv::Mat outRgb32F;
    cv::cvtColor(outLab, outRgb32F, cv::COLOR_Lab2RGB);

    for (int y = 0; y < h; ++y) {
        const std::uint8_t* origRow = origRgba8Premul + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4U;
        std::uint8_t* hdRow = hdRgba8Premul + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4U;
        const cv::Vec3f* rgbRow = outRgb32F.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x) {
            const std::uint8_t a = origRow[x * 4 + 3];
            if (a == 0) {
                hdRow[x * 4 + 0] = 0;
                hdRow[x * 4 + 1] = 0;
                hdRow[x * 4 + 2] = 0;
                hdRow[x * 4 + 3] = 0;
                continue;
            }
            const float alpha01 = static_cast<float>(a) / 255.0f;
            for (int c = 0; c < 3; ++c) {
                const float v = std::clamp(rgbRow[x][c], 0.0f, 1.0f) * 255.0f;
                const int premul = static_cast<int>(std::lround(v * alpha01));
                hdRow[x * 4 + c] = static_cast<std::uint8_t>(std::clamp(premul, 0, static_cast<int>(a)));
            }
            hdRow[x * 4 + 3] = a;
        }
    }
    return true;
}

void applyViewportEdgeFeatherAlpha(
    std::uint8_t* patchRgba8Premul,
    int w,
    int h,
    int strideBytes,
    bool featherLeft,
    bool featherTop,
    bool featherRight,
    bool featherBottom,
    int featherPx)
{
    if (!patchRgba8Premul || w <= 2 || h <= 2 || strideBytes < w * 4 || featherPx <= 0) {
        return;
    }
    if (!featherLeft && !featherTop && !featherRight && !featherBottom) {
        return;
    }

    const int fx = std::min(featherPx, w / 4);
    const int fy = std::min(featherPx, h / 4);
    if (fx <= 0 && fy <= 0) {
        return;
    }

    auto raisedCos = [](int dist, int span) noexcept -> float {
        if (span <= 0 || dist >= span) {
            return 1.0f;
        }
        const double t = static_cast<double>(std::max(0, dist) + 0.5) / static_cast<double>(span);
        return static_cast<float>(0.5 - 0.5 * std::cos(std::clamp(t, 0.0, 1.0) * kPi));
    };

    for (int y = 0; y < h; ++y) {
        float wy = 1.0f;
        if (featherTop && y < fy) {
            wy = std::min(wy, raisedCos(y, fy));
        }
        if (featherBottom && (h - 1 - y) < fy) {
            wy = std::min(wy, raisedCos(h - 1 - y, fy));
        }

        std::uint8_t* row = patchRgba8Premul + static_cast<std::size_t>(y) * static_cast<std::size_t>(strideBytes);
        for (int x = 0; x < w; ++x) {
            float wx = 1.0f;
            if (featherLeft && x < fx) {
                wx = std::min(wx, raisedCos(x, fx));
            }
            if (featherRight && (w - 1 - x) < fx) {
                wx = std::min(wx, raisedCos(w - 1 - x, fx));
            }
            const float weight = wx * wy;
            if (weight >= 0.999f) {
                continue;
            }
            const std::uint8_t a = row[x * 4 + 3];
            if (a == 0) {
                continue;
            }
            const int newA = std::clamp(static_cast<int>(std::lround(static_cast<float>(a) * weight)), 0, 255);
            row[x * 4 + 0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(row[x * 4 + 0] * weight)), 0, newA));
            row[x * 4 + 1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(row[x * 4 + 1] * weight)), 0, newA));
            row[x * 4 + 2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(row[x * 4 + 2] * weight)), 0, newA));
            row[x * 4 + 3] = static_cast<std::uint8_t>(newA);
        }
    }
}

} // namespace yh::algo
