#include "algo/matting/AlphaMattingOps.h"

#include "core/Tile.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>
#include <utility>

namespace yh::algo::matting {

namespace {

inline float clamp01(float v) noexcept
{
    return std::clamp(v, 0.0f, 1.0f);
}

inline float smoothstep(float edge0, float edge1, float x) noexcept
{
    if (std::fabs(edge1 - edge0) < 1e-6f) {
        return (x >= edge1) ? 1.0f : 0.0f;
    }
    const float t = clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}

// 三通道 RGB 彩色快速引导滤波（He et al. Fast Guided Filter）：
// 相比灰度引导滤波，对古书画中「明度相近但色相迥异」的朱砂印章/青绿衣纹与泛黄绢底具有极强的边缘贴合能力
cv::Mat fastColorGuidedFilter(const cv::Mat& guideRgb32F, const cv::Mat& srcProb32F, int radius, float eps)
{
    if (guideRgb32F.empty() || srcProb32F.empty() || radius < 1) {
        return srcProb32F.clone();
    }

    const int origW = guideRgb32F.cols;
    const int origH = guideRgb32F.rows;
    const int sub = (std::max(origW, origH) > 960 && radius >= 4) ? 2 : 1;
    const int subW = std::max(1, origW / sub);
    const int subH = std::max(1, origH / sub);
    const int subR = std::max(1, radius / sub);
    const cv::Size ksize(subR * 2 + 1, subR * 2 + 1);

    cv::Mat gSmall;
    cv::Mat pSmall;
    if (sub > 1) {
        cv::resize(guideRgb32F, gSmall, cv::Size(subW, subH), 0, 0, cv::INTER_AREA);
        cv::resize(srcProb32F, pSmall, cv::Size(subW, subH), 0, 0, cv::INTER_AREA);
    } else {
        gSmall = guideRgb32F;
        pSmall = srcProb32F;
    }

    std::vector<cv::Mat> ch(3);
    cv::split(gSmall, ch);
    const cv::Mat& Ir = ch[0];
    const cv::Mat& Ig = ch[1];
    const cv::Mat& Ib = ch[2];

    auto boxMean = [&](const cv::Mat& m) {
        cv::Mat out;
        cv::boxFilter(m, out, CV_32F, ksize, cv::Point(-1, -1), true, cv::BORDER_REFLECT_101);
        return out;
    };

    const cv::Mat meanR = boxMean(Ir);
    const cv::Mat meanG = boxMean(Ig);
    const cv::Mat meanB = boxMean(Ib);
    const cv::Mat meanP = boxMean(pSmall);

    const cv::Mat covRp = boxMean(Ir.mul(pSmall)) - meanR.mul(meanP);
    const cv::Mat covGp = boxMean(Ig.mul(pSmall)) - meanG.mul(meanP);
    const cv::Mat covBp = boxMean(Ib.mul(pSmall)) - meanB.mul(meanP);

    const cv::Mat varRR = boxMean(Ir.mul(Ir)) - meanR.mul(meanR) + eps;
    const cv::Mat varRG = boxMean(Ir.mul(Ig)) - meanR.mul(meanG);
    const cv::Mat varRB = boxMean(Ir.mul(Ib)) - meanR.mul(meanB);
    const cv::Mat varGG = boxMean(Ig.mul(Ig)) - meanG.mul(meanG) + eps;
    const cv::Mat varGB = boxMean(Ig.mul(Ib)) - meanG.mul(meanB);
    const cv::Mat varBB = boxMean(Ib.mul(Ib)) - meanB.mul(meanB) + eps;

    cv::Mat aR(subH, subW, CV_32FC1);
    cv::Mat aG(subH, subW, CV_32FC1);
    cv::Mat aB(subH, subW, CV_32FC1);
    cv::Mat b(subH, subW, CV_32FC1);

    for (int y = 0; y < subH; ++y) {
        const float* rr = varRR.ptr<float>(y);
        const float* rg = varRG.ptr<float>(y);
        const float* rb = varRB.ptr<float>(y);
        const float* gg = varGG.ptr<float>(y);
        const float* gb = varGB.ptr<float>(y);
        const float* bb = varBB.ptr<float>(y);
        const float* cr = covRp.ptr<float>(y);
        const float* cg = covGp.ptr<float>(y);
        const float* cb = covBp.ptr<float>(y);
        const float* mr = meanR.ptr<float>(y);
        const float* mg = meanG.ptr<float>(y);
        const float* mb = meanB.ptr<float>(y);
        const float* mp = meanP.ptr<float>(y);
        float* oar = aR.ptr<float>(y);
        float* oag = aG.ptr<float>(y);
        float* oab = aB.ptr<float>(y);
        float* ob = b.ptr<float>(y);

        for (int x = 0; x < subW; ++x) {
            // 3x3 对称正定协方差矩阵解析求逆（Cramer / 伴随矩阵）
            const float c00 = gg[x] * bb[x] - gb[x] * gb[x];
            const float c01 = rb[x] * gb[x] - rg[x] * bb[x];
            const float c02 = rg[x] * gb[x] - rb[x] * gg[x];
            const float c11 = rr[x] * bb[x] - rb[x] * rb[x];
            const float c12 = rg[x] * rb[x] - rr[x] * gb[x];
            const float c22 = rr[x] * gg[x] - rg[x] * rg[x];

            const float det = rr[x] * c00 + rg[x] * c01 + rb[x] * c02;
            if (det > 1e-12f) {
                const float invDet = 1.0f / det;
                const float ar = (c00 * cr[x] + c01 * cg[x] + c02 * cb[x]) * invDet;
                const float ag = (c01 * cr[x] + c11 * cg[x] + c12 * cb[x]) * invDet;
                const float ab = (c02 * cr[x] + c12 * cg[x] + c22 * cb[x]) * invDet;
                oar[x] = ar;
                oag[x] = ag;
                oab[x] = ab;
                ob[x] = mp[x] - (ar * mr[x] + ag * mg[x] + ab * mb[x]);
            } else {
                oar[x] = 0.0f;
                oag[x] = 0.0f;
                oab[x] = 0.0f;
                ob[x] = mp[x];
            }
        }
    }

    cv::Mat meanAR = boxMean(aR);
    cv::Mat meanAG = boxMean(aG);
    cv::Mat meanAB = boxMean(aB);
    cv::Mat meanBVal = boxMean(b);

    if (sub > 1) {
        cv::resize(meanAR, meanAR, cv::Size(origW, origH), 0, 0, cv::INTER_LINEAR);
        cv::resize(meanAG, meanAG, cv::Size(origW, origH), 0, 0, cv::INTER_LINEAR);
        cv::resize(meanAB, meanAB, cv::Size(origW, origH), 0, 0, cv::INTER_LINEAR);
        cv::resize(meanBVal, meanBVal, cv::Size(origW, origH), 0, 0, cv::INTER_LINEAR);
    }

    cv::Mat out(origH, origW, CV_32FC1);
    for (int y = 0; y < origH; ++y) {
        const cv::Vec3f* gRow = guideRgb32F.ptr<cv::Vec3f>(y);
        const float* arRow = meanAR.ptr<float>(y);
        const float* agRow = meanAG.ptr<float>(y);
        const float* abRow = meanAB.ptr<float>(y);
        const float* bRow = meanBVal.ptr<float>(y);
        float* oRow = out.ptr<float>(y);
        for (int x = 0; x < origW; ++x) {
            const float q = arRow[x] * gRow[x][0] + agRow[x] * gRow[x][1] + abRow[x] * gRow[x][2] + bRow[x];
            oRow[x] = clamp01(q);
        }
    }
    return out;
}

// 核心软 Alpha 精修管线：边界带限定 RGB 引导滤波 + 等距轮廓缩扩 + 手动笔刷叠合 + 高斯羽化
cv::Mat runRefineAlphaPipeline(
    const cv::Mat& rgb8Mat,
    const cv::Mat& validAlpha8Mat,
    const cv::Mat& aiProb32F,
    const cv::Mat* manualOverride8Mat,
    const MattingRefineParams& params,
    double scaleRelativeToCanvas)
{
    const int w = aiProb32F.cols;
    const int h = aiProb32F.rows;

    cv::Mat prob = aiProb32F.clone();

    // 1. 先应用手动保留/擦除修补（128 = 中性，>128 强制保留，<128 强制擦除）
    if (manualOverride8Mat && !manualOverride8Mat->empty()
        && manualOverride8Mat->cols == w && manualOverride8Mat->rows == h) {
        for (int y = 0; y < h; ++y) {
            const std::uint8_t* mRow = manualOverride8Mat->ptr<std::uint8_t>(y);
            float* pRow = prob.ptr<float>(y);
            for (int x = 0; x < w; ++x) {
                const int mv = static_cast<int>(mRow[x]);
                if (mv > 128) {
                    const float k = static_cast<float>(mv - 128) / 127.0f;
                    pRow[x] = pRow[x] * (1.0f - k) + k;
                } else if (mv < 128) {
                    const float e = static_cast<float>(128 - mv) / 128.0f;
                    pRow[x] *= (1.0f - e);
                }
            }
        }
    }

    // 2. 边界带限定三通道 RGB 引导滤波（仅在轮廓过渡带贴合原图墨线/衣纹，绝不误穿前景内部深墨线）
    const int strengthInt = std::clamp(params.edgeRefineStrength, 0, 100);
    if (strengthInt > 0 && !rgb8Mat.empty()) {
        const float strength = static_cast<float>(strengthInt) / 100.0f;
        cv::Mat guide32F;
        rgb8Mat.convertTo(guide32F, CV_32FC3, 1.0 / 255.0);

        const int minDim = std::min(w, h);
        const int radius = std::clamp(static_cast<int>(std::lround(4.0 + strength * 10.0)), 3, std::max(3, minDim / 8));
        const float eps = 0.0025f - strength * 0.0020f; // 强度越高，eps 越小，贴边越锐利
        cv::Mat guided = fastColorGuidedFilter(guide32F, prob, radius, std::max(2e-4f, eps));

        cv::Mat bin(h, w, CV_8UC1);
        cv::Mat invBin(h, w, CV_8UC1);
        bool hasFg = false;
        bool hasBg = false;
        for (int y = 0; y < h; ++y) {
            const float* pRow = prob.ptr<float>(y);
            std::uint8_t* bRow = bin.ptr<std::uint8_t>(y);
            std::uint8_t* ibRow = invBin.ptr<std::uint8_t>(y);
            for (int x = 0; x < w; ++x) {
                if (pRow[x] >= 0.5f) {
                    bRow[x] = 255;
                    ibRow[x] = 0;
                    hasFg = true;
                } else {
                    bRow[x] = 0;
                    ibRow[x] = 255;
                    hasBg = true;
                }
            }
        }

        if (hasFg && hasBg) {
            cv::Mat distIn;
            cv::Mat distOut;
            cv::distanceTransform(bin, distIn, cv::DIST_L2, 3);
            cv::distanceTransform(invBin, distOut, cv::DIST_L2, 3);
            const float bandR = std::clamp(static_cast<float>(radius) * 1.45f, 5.0f, 24.0f);
            for (int y = 0; y < h; ++y) {
                float* pRow = prob.ptr<float>(y);
                const float* gRow = guided.ptr<float>(y);
                const float* diRow = distIn.ptr<float>(y);
                const float* doRow = distOut.ptr<float>(y);
                const std::uint8_t* mRow = (manualOverride8Mat && !manualOverride8Mat->empty())
                    ? manualOverride8Mat->ptr<std::uint8_t>(y)
                    : nullptr;
                for (int x = 0; x < w; ++x) {
                    // 手动强涂区域保持用户主导，减少被引导滤波回拉
                    float manualLock = 1.0f;
                    if (mRow && mRow[x] != 128) {
                        const float force = std::fabs(static_cast<float>(static_cast<int>(mRow[x]) - 128)) / 128.0f;
                        manualLock = 1.0f - force * 0.85f;
                    }
                    const float edgeDist = (diRow[x] > 0.0f) ? diRow[x] : doRow[x];
                    const float bandW = (1.0f - smoothstep(bandR * 0.25f, bandR, edgeDist)) * strength * manualLock;
                    // 将引导滤波后边缘稍微对比拉伸，防止边界发灰
                    const float crispGuided = smoothstep(0.18f, 0.82f, gRow[x]);
                    pRow[x] = clamp01(pRow[x] * (1.0f - bandW) + crispGuided * bandW);
                }
            }
        }
    }

    // 3. 等距轮廓缩扩（负值收缩收掉泛黄底边，正值外扩补全毛边；欧氏距离场无锯齿）
    const double scaledExpand = static_cast<double>(std::clamp(params.expandShrinkPx, -10, 10)) * scaleRelativeToCanvas;
    if (std::fabs(scaledExpand) >= 0.35) {
        cv::Mat bin(h, w, CV_8UC1);
        cv::Mat invBin(h, w, CV_8UC1);
        bool hasFg = false;
        bool hasBg = false;
        for (int y = 0; y < h; ++y) {
            const float* pRow = prob.ptr<float>(y);
            std::uint8_t* bRow = bin.ptr<std::uint8_t>(y);
            std::uint8_t* ibRow = invBin.ptr<std::uint8_t>(y);
            for (int x = 0; x < w; ++x) {
                if (pRow[x] >= 0.5f) {
                    bRow[x] = 255;
                    ibRow[x] = 0;
                    hasFg = true;
                } else {
                    bRow[x] = 0;
                    ibRow[x] = 255;
                    hasBg = true;
                }
            }
        }
        if (hasFg && hasBg) {
            cv::Mat distIn;
            cv::Mat distOut;
            cv::distanceTransform(bin, distIn, cv::DIST_L2, 3);
            cv::distanceTransform(invBin, distOut, cv::DIST_L2, 3);
            const float shift = static_cast<float>(scaledExpand);
            for (int y = 0; y < h; ++y) {
                float* pRow = prob.ptr<float>(y);
                const float* diRow = distIn.ptr<float>(y);
                const float* doRow = distOut.ptr<float>(y);
                for (int x = 0; x < w; ++x) {
                    // signedDist > 0 在内部，< 0 在外部
                    const float sd = (diRow[x] > 0.0f) ? (diRow[x] - 0.5f) : -(doRow[x] - 0.5f);
                    const float shifted = sd + shift;
                    // 在轮廓附近 1.5px 内保持柔和抗锯齿，保留原有半透明细节
                    const float shiftedMask = smoothstep(-0.75f, 0.75f, shifted);
                    if (shift < 0.0f) {
                        pRow[x] = std::min(pRow[x], shiftedMask);
                    } else {
                        pRow[x] = std::max(pRow[x], shiftedMask);
                    }
                }
            }
        }
    }

    // 4. 边缘羽化
    const double scaledFeather = static_cast<double>(std::clamp(params.featherRadiusPx, 0, 20)) * scaleRelativeToCanvas;
    if (scaledFeather >= 0.5) {
        const double sigma = std::max(0.45, scaledFeather * 0.55);
        int k = std::max(3, static_cast<int>(std::ceil(sigma * 3.0)) * 2 + 1);
        k = std::min(k, 51);
        cv::GaussianBlur(prob, prob, cv::Size(k, k), sigma, sigma, cv::BORDER_REPLICATE);
    }

    // 5. 乘以源图层有效不透明度（已透明区域始终保持透明）
    if (!validAlpha8Mat.empty() && validAlpha8Mat.cols == w && validAlpha8Mat.rows == h) {
        for (int y = 0; y < h; ++y) {
            const std::uint8_t* aRow = validAlpha8Mat.ptr<std::uint8_t>(y);
            float* pRow = prob.ptr<float>(y);
            for (int x = 0; x < w; ++x) {
                if (aRow[x] == 0) {
                    pRow[x] = 0.0f;
                } else if (aRow[x] < 255) {
                    pRow[x] *= (static_cast<float>(aRow[x]) / 255.0f);
                }
            }
        }
    }

    return prob;
}

} // namespace

bool readRoiWorkingImage(
    const core::PaintDevice& sourceDevice,
    const QSize& canvasSize,
    const QRect& roiCanvasRect,
    int maxWorkingEdge,
    std::vector<std::uint8_t>& outRgb8,
    std::vector<std::uint8_t>& outAlpha8,
    QSize& outWorkingSize)
{
    outRgb8.clear();
    outAlpha8.clear();
    outWorkingSize = {};

    const QRect clampedRoi = roiCanvasRect.intersected(QRect(QPoint(0, 0), canvasSize));
    if (!clampedRoi.isValid() || clampedRoi.isEmpty()) {
        return false;
    }

    const int rw = clampedRoi.width();
    const int rh = clampedRoi.height();
    int workW = rw;
    int workH = rh;
    if (maxWorkingEdge > 0 && std::max(rw, rh) > maxWorkingEdge) {
        const double sc = static_cast<double>(maxWorkingEdge) / static_cast<double>(std::max(rw, rh));
        workW = std::max(1, static_cast<int>(std::lround(rw * sc)));
        workH = std::max(1, static_cast<int>(std::lround(rh * sc)));
    }

    std::vector<std::uint8_t> premul(static_cast<std::size_t>(workW) * workH * 4U, 0);
    if (workW == rw && workH == rh) {
        sourceDevice.readRect(clampedRoi, premul.data(), workW * 4);
    } else {
        sourceDevice.renderThumbnailRgba8(clampedRoi, workW, workH, premul.data(), workW * 4);
    }

    outRgb8.resize(static_cast<std::size_t>(workW) * workH * 3U);
    outAlpha8.resize(static_cast<std::size_t>(workW) * workH);
    constexpr int kBgGray = 240; // 透明底合成浅米灰底，利于模型区分墨线
    for (int y = 0; y < workH; ++y) {
        const std::uint8_t* srcRow = premul.data() + static_cast<std::size_t>(y) * workW * 4U;
        std::uint8_t* rgbRow = outRgb8.data() + static_cast<std::size_t>(y) * workW * 3U;
        std::uint8_t* aRow = outAlpha8.data() + static_cast<std::size_t>(y) * workW;
        for (int x = 0; x < workW; ++x) {
            const int a = static_cast<int>(srcRow[x * 4 + 3]);
            aRow[x] = static_cast<std::uint8_t>(a);
            if (a == 255) {
                rgbRow[x * 3 + 0] = srcRow[x * 4 + 0];
                rgbRow[x * 3 + 1] = srcRow[x * 4 + 1];
                rgbRow[x * 3 + 2] = srcRow[x * 4 + 2];
            } else if (a == 0) {
                rgbRow[x * 3 + 0] = kBgGray;
                rgbRow[x * 3 + 1] = kBgGray;
                rgbRow[x * 3 + 2] = kBgGray;
            } else {
                const int invA = 255 - a;
                for (int c = 0; c < 3; ++c) {
                    const int v = static_cast<int>(srcRow[x * 4 + c]) + (kBgGray * invA + 127) / 255;
                    rgbRow[x * 3 + c] = static_cast<std::uint8_t>(std::clamp(v, 0, 255));
                }
            }
        }
    }

    outWorkingSize = QSize(workW, workH);
    return true;
}

bool refineMattingAlphaWorking(
    const std::vector<std::uint8_t>& rgb8,
    const std::vector<std::uint8_t>& validAlpha8,
    int w,
    int h,
    const std::vector<float>& aiProb01,
    const std::vector<std::uint8_t>* manualBrushOverride8,
    const MattingRefineParams& params,
    std::vector<std::uint8_t>& outAlpha8)
{
    outAlpha8.clear();
    const std::size_t n = static_cast<std::size_t>(w) * h;
    if (w <= 0 || h <= 0 || aiProb01.size() != n || rgb8.size() != n * 3U) {
        return false;
    }

    cv::Mat rgbMat(h, w, CV_8UC3, const_cast<std::uint8_t*>(rgb8.data()));
    cv::Mat validAMat;
    if (validAlpha8.size() == n) {
        validAMat = cv::Mat(h, w, CV_8UC1, const_cast<std::uint8_t*>(validAlpha8.data()));
    }
    cv::Mat probMat(h, w, CV_32FC1, const_cast<float*>(aiProb01.data()));
    cv::Mat overrideMat;
    if (manualBrushOverride8 && manualBrushOverride8->size() == n) {
        overrideMat = cv::Mat(h, w, CV_8UC1, const_cast<std::uint8_t*>(manualBrushOverride8->data()));
    }

    const cv::Mat refined = runRefineAlphaPipeline(
        rgbMat,
        validAMat,
        probMat,
        overrideMat.empty() ? nullptr : &overrideMat,
        params,
        1.0);

    outAlpha8.resize(n);
    for (int y = 0; y < h; ++y) {
        const float* rRow = refined.ptr<float>(y);
        std::uint8_t* oRow = outAlpha8.data() + static_cast<std::size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            oRow[x] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(rRow[x] * 255.0f)), 0, 255));
        }
    }
    return true;
}

void decontaminatePremulForeground(
    std::uint8_t* rgba8Premul,
    int w,
    int h,
    int strideBytes,
    int radiusPx)
{
    if (!rgba8Premul || w <= 2 || h <= 2 || strideBytes < w * 4 || radiusPx <= 0) {
        return;
    }

    // 收集高置信度纯前景核心像素（alpha >= 242），向外模糊扩散出干净前景色，净化半透明边界带的泛黄绢/纸底色
    cv::Mat sumRgb(h, w, CV_32FC3, cv::Scalar(0.0f, 0.0f, 0.0f));
    cv::Mat weight(h, w, CV_32FC1, cv::Scalar(0.0f));
    bool hasEdge = false;
    bool hasSolid = false;

    for (int y = 0; y < h; ++y) {
        const std::uint8_t* row = rgba8Premul + static_cast<std::size_t>(y) * strideBytes;
        cv::Vec3f* sRow = sumRgb.ptr<cv::Vec3f>(y);
        float* wRow = weight.ptr<float>(y);
        for (int x = 0; x < w; ++x) {
            const std::uint8_t a = row[x * 4 + 3];
            if (a >= 242) {
                const float invA = 255.0f / static_cast<float>(a);
                sRow[x] = cv::Vec3f(
                    std::min(255.0f, row[x * 4 + 0] * invA),
                    std::min(255.0f, row[x * 4 + 1] * invA),
                    std::min(255.0f, row[x * 4 + 2] * invA));
                wRow[x] = 1.0f;
                hasSolid = true;
            } else if (a > 0) {
                hasEdge = true;
            }
        }
    }

    if (!hasEdge || !hasSolid) {
        return;
    }

    const int k = std::clamp(radiusPx * 2 + 1, 3, 31);
    const double sigma = std::max(1.0, static_cast<double>(radiusPx) * 0.65);
    cv::Mat blurRgb;
    cv::Mat blurW;
    cv::GaussianBlur(sumRgb, blurRgb, cv::Size(k, k), sigma, sigma, cv::BORDER_REPLICATE);
    cv::GaussianBlur(weight, blurW, cv::Size(k, k), sigma, sigma, cv::BORDER_REPLICATE);

    for (int y = 0; y < h; ++y) {
        std::uint8_t* row = rgba8Premul + static_cast<std::size_t>(y) * strideBytes;
        const cv::Vec3f* bRgbRow = blurRgb.ptr<cv::Vec3f>(y);
        const float* bWRow = blurW.ptr<float>(y);
        for (int x = 0; x < w; ++x) {
            const std::uint8_t a = row[x * 4 + 3];
            if (a == 0 || a >= 242) {
                continue;
            }
            const float bw = bWRow[x];
            if (bw < 1e-3f) {
                continue;
            }
            const float alpha01 = static_cast<float>(a) / 255.0f;
            const float invA = 1.0f / alpha01;
            const float mix = std::clamp((1.0f - alpha01) * 0.90f, 0.0f, 0.90f);
            const cv::Vec3f clean = bRgbRow[x] / bw;
            for (int c = 0; c < 3; ++c) {
                const float straightOrig = std::min(255.0f, static_cast<float>(row[x * 4 + c]) * invA);
                const float straightNew = straightOrig * (1.0f - mix) + clean[c] * mix;
                const int premulNew = static_cast<int>(std::lround(straightNew * alpha01));
                row[x * 4 + c] = static_cast<std::uint8_t>(std::clamp(premulNew, 0, static_cast<int>(a)));
            }
        }
    }
}

MattingFullResOutput buildFullResMattingOutput(
    const core::PaintDevice& sourceDevice,
    const QSize& canvasSize,
    const QRect& roiCanvasRect,
    const QSize& workingSize,
    const std::vector<float>& aiProb01,
    const std::vector<std::uint8_t>* manualBrushOverride8,
    const MattingRefineParams& params,
    bool needForegroundRgba,
    const MattingProgressFn& onProgress,
    const std::atomic<bool>* cancelFlag)
{
    MattingFullResOutput out;
    auto isCancelled = [&]() {
        return cancelFlag && cancelFlag->load(std::memory_order_acquire);
    };
    auto report = [&](int pct, const QString& text) {
        if (onProgress) {
            onProgress(std::clamp(pct, 0, 100), text);
        }
    };

    const QRect roi = roiCanvasRect.intersected(QRect(QPoint(0, 0), canvasSize));
    if (!roi.isValid() || roi.isEmpty() || !workingSize.isValid() || workingSize.isEmpty()) {
        out.errorMessage = QStringLiteral("抠图区域无效。");
        return out;
    }
    const std::size_t workN = static_cast<std::size_t>(workingSize.width()) * workingSize.height();
    if (aiProb01.size() != workN) {
        out.errorMessage = QStringLiteral("抠图概率图尺寸不匹配。");
        return out;
    }

    report(10, QStringLiteral("正在准备原分辨率边缘精修..."));
    if (isCancelled()) {
        out.cancelled = true;
        return out;
    }

    const int rw = roi.width();
    const int rh = roi.height();
    const bool directFullResRefine = (std::max(rw, rh) <= 2560 && static_cast<std::int64_t>(rw) * rh <= 4200000LL);

    cv::Mat workProbMat(workingSize.height(), workingSize.width(), CV_32FC1, const_cast<float*>(aiProb01.data()));
    cv::Mat workOverrideMat;
    if (manualBrushOverride8 && manualBrushOverride8->size() == workN) {
        workOverrideMat = cv::Mat(
            workingSize.height(),
            workingSize.width(),
            CV_8UC1,
            const_cast<std::uint8_t*>(manualBrushOverride8->data()));
    }

    // 情况 A：中小型 ROI（<= 2560px 且 <= 4.2MP）——直接 1:1 原分辨率执行三通道 RGB 引导精抠与去色溢，发丝/墨线极度锐利
    if (directFullResRefine) {
        std::vector<std::uint8_t> srcPremul(static_cast<std::size_t>(rw) * rh * 4U, 0);
        sourceDevice.readRect(roi, srcPremul.data(), rw * 4);
        if (isCancelled()) {
            out.cancelled = true;
            return out;
        }

        cv::Mat rgb8(rh, rw, CV_8UC3);
        cv::Mat validA(rh, rw, CV_8UC1);
        for (int y = 0; y < rh; ++y) {
            const std::uint8_t* sRow = srcPremul.data() + static_cast<std::size_t>(y) * rw * 4U;
            cv::Vec3b* rRow = rgb8.ptr<cv::Vec3b>(y);
            std::uint8_t* aRow = validA.ptr<std::uint8_t>(y);
            for (int x = 0; x < rw; ++x) {
                const int a = static_cast<int>(sRow[x * 4 + 3]);
                aRow[x] = static_cast<std::uint8_t>(a);
                if (a == 255) {
                    rRow[x] = cv::Vec3b(sRow[x * 4 + 0], sRow[x * 4 + 1], sRow[x * 4 + 2]);
                } else if (a == 0) {
                    rRow[x] = cv::Vec3b(240, 240, 240);
                } else {
                    const int invA = 255 - a;
                    rRow[x] = cv::Vec3b(
                        static_cast<std::uint8_t>(std::clamp(static_cast<int>(sRow[x * 4 + 0]) + (240 * invA + 127) / 255, 0, 255)),
                        static_cast<std::uint8_t>(std::clamp(static_cast<int>(sRow[x * 4 + 1]) + (240 * invA + 127) / 255, 0, 255)),
                        static_cast<std::uint8_t>(std::clamp(static_cast<int>(sRow[x * 4 + 2]) + (240 * invA + 127) / 255, 0, 255)));
                }
            }
        }

        cv::Mat fullProb;
        if (workingSize.width() == rw && workingSize.height() == rh) {
            fullProb = workProbMat;
        } else {
            cv::resize(workProbMat, fullProb, cv::Size(rw, rh), 0, 0, cv::INTER_LINEAR);
        }

        cv::Mat fullOverride;
        if (!workOverrideMat.empty()) {
            if (workingSize.width() == rw && workingSize.height() == rh) {
                fullOverride = workOverrideMat;
            } else {
                cv::resize(workOverrideMat, fullOverride, cv::Size(rw, rh), 0, 0, cv::INTER_LINEAR);
            }
        }

        report(40, QStringLiteral("正在原分辨率边缘贴合与精修..."));
        const cv::Mat refined = runRefineAlphaPipeline(
            rgb8,
            validA,
            fullProb,
            fullOverride.empty() ? nullptr : &fullOverride,
            params,
            1.0);

        if (isCancelled()) {
            out.cancelled = true;
            return out;
        }

        std::vector<std::uint8_t> alphaBuf(static_cast<std::size_t>(rw) * rh, 0);
        int minX = rw;
        int minY = rh;
        int maxX = -1;
        int maxY = -1;
        for (int y = 0; y < rh; ++y) {
            const float* rRow = refined.ptr<float>(y);
            std::uint8_t* aOut = alphaBuf.data() + static_cast<std::size_t>(y) * rw;
            for (int x = 0; x < rw; ++x) {
                const int av = std::clamp(static_cast<int>(std::lround(rRow[x] * 255.0f)), 0, 255);
                aOut[x] = static_cast<std::uint8_t>(av);
                if (av > 0) {
                    minX = std::min(minX, x);
                    minY = std::min(minY, y);
                    maxX = std::max(maxX, x);
                    maxY = std::max(maxY, y);
                }
            }
        }

        if (maxX < minX || maxY < minY) {
            out.ok = true;
            out.empty = true;
            return out;
        }

        const QRect tightLocal(minX, minY, maxX - minX + 1, maxY - minY + 1);
        out.tightBoundsCanvas = tightLocal.translated(roi.topLeft());

        report(70, QStringLiteral("正在写入稀疏分块结果..."));
        auto alphaDev = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
        alphaDev->writeRect(
            out.tightBoundsCanvas,
            alphaBuf.data() + static_cast<std::size_t>(minY) * rw + minX,
            rw);
        out.alphaMaskDevice = std::move(alphaDev);

        if (needForegroundRgba) {
            const int tw = tightLocal.width();
            const int th = tightLocal.height();
            std::vector<std::uint8_t> fgBuf(static_cast<std::size_t>(tw) * th * 4U, 0);
            for (int y = 0; y < th; ++y) {
                const std::uint8_t* srcRow = srcPremul.data()
                    + (static_cast<std::size_t>(minY + y) * rw + minX) * 4U;
                const std::uint8_t* mRow = alphaBuf.data()
                    + static_cast<std::size_t>(minY + y) * rw + minX;
                std::uint8_t* dstRow = fgBuf.data() + static_cast<std::size_t>(y) * tw * 4U;
                for (int x = 0; x < tw; ++x) {
                    const std::uint8_t srcA = srcRow[x * 4 + 3];
                    const std::uint8_t m = mRow[x];
                    if (srcA == 0 || m == 0) {
                        continue;
                    }
                    const int newA = (static_cast<int>(srcA) * static_cast<int>(m) + 127) / 255;
                    if (newA <= 0) {
                        continue;
                    }
                    const float ratio = static_cast<float>(newA) / static_cast<float>(srcA);
                    dstRow[x * 4 + 0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(srcRow[x * 4 + 0] * ratio)), 0, newA));
                    dstRow[x * 4 + 1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(srcRow[x * 4 + 1] * ratio)), 0, newA));
                    dstRow[x * 4 + 2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(srcRow[x * 4 + 2] * ratio)), 0, newA));
                    dstRow[x * 4 + 3] = static_cast<std::uint8_t>(newA);
                }
            }
            if (params.decontaminateEdges) {
                report(84, QStringLiteral("正在执行边缘去色溢净化..."));
                decontaminatePremulForeground(fgBuf.data(), tw, th, tw * 4, 5);
            }
            auto fgDev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
            fgDev->writeRect(out.tightBoundsCanvas, fgBuf.data(), tw * 4);
            out.foregroundRgbaDevice = std::move(fgDev);
        }

        out.ok = true;
        out.empty = false;
        report(100, QStringLiteral("抠图完成"));
        return out;
    }

    // 情况 B：超大 ROI（1GB TIF 大范围抠图）——工作分辨率精修 + 零整图内存的多线程分块回写
    std::vector<std::uint8_t> workRgb8;
    std::vector<std::uint8_t> workAlpha8;
    QSize fetchedSize;
    if (!readRoiWorkingImage(
            sourceDevice,
            canvasSize,
            roi,
            std::max(workingSize.width(), workingSize.height()),
            workRgb8,
            workAlpha8,
            fetchedSize)) {
        out.errorMessage = QStringLiteral("读取大图工作区失败。");
        return out;
    }

    cv::Mat workRgbMat(fetchedSize.height(), fetchedSize.width(), CV_8UC3, workRgb8.data());
    cv::Mat workValidAMat(fetchedSize.height(), fetchedSize.width(), CV_8UC1, workAlpha8.data());
    cv::Mat probForRefine = workProbMat;
    cv::Mat ovForRefine = workOverrideMat;
    if (fetchedSize != workingSize) {
        cv::resize(workProbMat, probForRefine, cv::Size(fetchedSize.width(), fetchedSize.height()), 0, 0, cv::INTER_LINEAR);
        if (!workOverrideMat.empty()) {
            cv::resize(workOverrideMat, ovForRefine, cv::Size(fetchedSize.width(), fetchedSize.height()), 0, 0, cv::INTER_LINEAR);
        }
    }

    const double scaleToCanvas = static_cast<double>(fetchedSize.width()) / static_cast<double>(rw);
    report(35, QStringLiteral("正在对大图蒙版执行引导精修..."));
    const cv::Mat refinedWork = runRefineAlphaPipeline(
        workRgbMat,
        workValidAMat,
        probForRefine,
        ovForRefine.empty() ? nullptr : &ovForRefine,
        params,
        scaleToCanvas);

    if (isCancelled()) {
        out.cancelled = true;
        return out;
    }

    const int fw = refinedWork.cols;
    const int fh = refinedWork.rows;
    const double sx = static_cast<double>(fw) / static_cast<double>(rw);
    const double sy = static_cast<double>(fh) / static_cast<double>(rh);

    auto sampleRefinedBilinear = [&](int canvasX, int canvasY) noexcept -> float {
        const double fx = (static_cast<double>(canvasX - roi.left()) + 0.5) * sx - 0.5;
        const double fy = (static_cast<double>(canvasY - roi.top()) + 0.5) * sy - 0.5;
        const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, fw - 1);
        const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, fh - 1);
        const int x1 = std::min(x0 + 1, fw - 1);
        const int y1 = std::min(y0 + 1, fh - 1);
        const float tx = static_cast<float>(std::clamp(fx - x0, 0.0, 1.0));
        const float ty = static_cast<float>(std::clamp(fy - y0, 0.0, 1.0));
        const float v00 = refinedWork.at<float>(y0, x0);
        const float v10 = refinedWork.at<float>(y0, x1);
        const float v01 = refinedWork.at<float>(y1, x0);
        const float v11 = refinedWork.at<float>(y1, x1);
        const float top = v00 + (v10 - v00) * tx;
        const float bot = v01 + (v11 - v01) * tx;
        return clamp01(top + (bot - top) * ty);
    };

    const core::TileCoord tMin = core::PaintDevice::pixelToTile(roi.left(), roi.top());
    const core::TileCoord tMax = core::PaintDevice::pixelToTile(roi.right(), roi.bottom());
    const int txStart = tMin.x;
    const int tyStart = tMin.y;
    const int txEnd = tMax.x;
    const int tyEnd = tMax.y;

    std::vector<core::TileCoord> candidateTiles;
    candidateTiles.reserve(static_cast<std::size_t>(txEnd - txStart + 1) * static_cast<std::size_t>(tyEnd - tyStart + 1));
    for (int ty = tyStart; ty <= tyEnd; ++ty) {
        for (int tx = txStart; tx <= txEnd; ++tx) {
            if (sourceDevice.tileForRead(core::TileCoord{tx, ty})) {
                candidateTiles.push_back(core::TileCoord{tx, ty});
            }
        }
    }

    report(55, QStringLiteral("正在多线程分块回写原分辨率像素..."));
    const std::size_t workerCount = std::min<std::size_t>(
        std::max<std::size_t>(1U, std::thread::hardware_concurrency()),
        std::max<std::size_t>(1U, candidateTiles.size()));

    struct WorkerOut {
        std::vector<std::pair<core::TileCoord, std::shared_ptr<core::Tile>>> alphaTiles;
        std::vector<std::pair<core::TileCoord, std::shared_ptr<core::Tile>>> fgTiles;
        int minX = 1 << 30;
        int minY = 1 << 30;
        int maxX = -1;
        int maxY = -1;
    };
    std::vector<WorkerOut> workerOutputs(workerCount);

    auto processTiles = [&](std::size_t wi, std::size_t begin, std::size_t end) {
        auto& wo = workerOutputs[wi];
        std::uint8_t alphaTileBuf[core::kTileSize * core::kTileSize];
        std::uint8_t fgTileBuf[core::kTileSize * core::kTileSize * 4];
        for (std::size_t idx = begin; idx < end; ++idx) {
            if (isCancelled()) {
                return;
            }
            const core::TileCoord coord = candidateTiles[idx];
            const auto srcTile = sourceDevice.tileForRead(coord);
            if (!srcTile) {
                continue;
            }
            const int baseX = coord.x * core::kTileSize;
            const int baseY = coord.y * core::kTileSize;
            std::memset(alphaTileBuf, 0, sizeof(alphaTileBuf));
            if (needForegroundRgba) {
                std::memset(fgTileBuf, 0, sizeof(fgTileBuf));
            }
            bool anyAlpha = false;
            bool allOpaque = true;
            const std::uint8_t* srcData = srcTile->data();
            for (int ly = 0; ly < core::kTileSize; ++ly) {
                const int gy = baseY + ly;
                if (gy < roi.top() || gy > roi.bottom()) {
                    allOpaque = false;
                    continue;
                }
                const std::uint8_t* sRow = srcData + static_cast<std::size_t>(ly) * core::kTileSize * 4U;
                std::uint8_t* aRow = alphaTileBuf + static_cast<std::size_t>(ly) * core::kTileSize;
                std::uint8_t* fRow = fgTileBuf + static_cast<std::size_t>(ly) * core::kTileSize * 4U;
                for (int lx = 0; lx < core::kTileSize; ++lx) {
                    const int gx = baseX + lx;
                    if (gx < roi.left() || gx > roi.right()) {
                        allOpaque = false;
                        continue;
                    }
                    const std::uint8_t srcA = sRow[lx * 4 + 3];
                    if (srcA == 0) {
                        allOpaque = false;
                        continue;
                    }
                    const float m = sampleRefinedBilinear(gx, gy);
                    const int av = std::clamp(static_cast<int>(std::lround(m * 255.0f)), 0, 255);
                    if (av <= 0) {
                        allOpaque = false;
                        continue;
                    }
                    aRow[lx] = static_cast<std::uint8_t>(av);
                    anyAlpha = true;
                    wo.minX = std::min(wo.minX, gx);
                    wo.minY = std::min(wo.minY, gy);
                    wo.maxX = std::max(wo.maxX, gx);
                    wo.maxY = std::max(wo.maxY, gy);

                    if (needForegroundRgba) {
                        const int newA = (static_cast<int>(srcA) * av + 127) / 255;
                        if (newA < 255) {
                            allOpaque = false;
                        }
                        if (newA > 0) {
                            const float ratio = static_cast<float>(newA) / static_cast<float>(srcA);
                            fRow[lx * 4 + 0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sRow[lx * 4 + 0] * ratio)), 0, newA));
                            fRow[lx * 4 + 1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sRow[lx * 4 + 1] * ratio)), 0, newA));
                            fRow[lx * 4 + 2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(sRow[lx * 4 + 2] * ratio)), 0, newA));
                            fRow[lx * 4 + 3] = static_cast<std::uint8_t>(newA);
                        }
                    }
                }
            }

            if (anyAlpha) {
                auto aTile = std::make_shared<core::Tile>(core::PixelFormat::Alpha8, false);
                std::memcpy(aTile->data(), alphaTileBuf, sizeof(alphaTileBuf));
                wo.alphaTiles.emplace_back(coord, std::move(aTile));
                if (needForegroundRgba) {
                    if (params.decontaminateEdges && !allOpaque) {
                        decontaminatePremulForeground(fgTileBuf, core::kTileSize, core::kTileSize, core::kTileSize * 4, 3);
                    }
                    auto fTile = std::make_shared<core::Tile>(core::PixelFormat::Rgba8Premul, false);
                    std::memcpy(fTile->data(), fgTileBuf, sizeof(fgTileBuf));
                    fTile->setFullyOpaque(allOpaque);
                    wo.fgTiles.emplace_back(coord, std::move(fTile));
                }
            }
        }
    };

    if (workerCount > 1) {
        std::vector<std::thread> threads;
        threads.reserve(workerCount);
        const std::size_t chunk = (candidateTiles.size() + workerCount - 1U) / workerCount;
        for (std::size_t wi = 0; wi < workerCount; ++wi) {
            const std::size_t b = wi * chunk;
            const std::size_t e = std::min(candidateTiles.size(), b + chunk);
            if (b < e) {
                threads.emplace_back(processTiles, wi, b, e);
            }
        }
        for (auto& t : threads) {
            t.join();
        }
    } else if (!candidateTiles.empty()) {
        processTiles(0, 0, candidateTiles.size());
    }

    if (isCancelled()) {
        out.cancelled = true;
        return out;
    }

    auto alphaDev = std::make_shared<core::PaintDevice>(core::PixelFormat::Alpha8);
    auto fgDev = needForegroundRgba
        ? std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul)
        : nullptr;
    int minX = 1 << 30;
    int minY = 1 << 30;
    int maxX = -1;
    int maxY = -1;
    for (auto& wo : workerOutputs) {
        if (wo.maxX >= wo.minX) {
            minX = std::min(minX, wo.minX);
            minY = std::min(minY, wo.minY);
            maxX = std::max(maxX, wo.maxX);
            maxY = std::max(maxY, wo.maxY);
        }
        for (auto& kv : wo.alphaTiles) {
            alphaDev->setTile(kv.first, std::move(kv.second));
        }
        if (fgDev) {
            for (auto& kv : wo.fgTiles) {
                fgDev->setTile(kv.first, std::move(kv.second));
            }
        }
    }

    if (maxX < minX || maxY < minY) {
        out.ok = true;
        out.empty = true;
        return out;
    }

    out.ok = true;
    out.empty = false;
    out.tightBoundsCanvas = QRect(minX, minY, maxX - minX + 1, maxY - minY + 1);
    out.alphaMaskDevice = std::move(alphaDev);
    out.foregroundRgbaDevice = std::move(fgDev);
    report(100, QStringLiteral("抠图完成"));
    return out;
}

} // namespace yh::algo::matting
