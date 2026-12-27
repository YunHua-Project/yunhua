#include "algo/book/BookScanEnhanceOps.h"

#include "core/Tile.h"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace yh::algo {

namespace {

inline bool isCancelled(const std::atomic<bool>* cancelFlag) noexcept
{
    return cancelFlag && cancelFlag->load(std::memory_order_acquire);
}

// 从稀疏分块 PaintDevice (Rgba8Premul) 读取并合成至不透明白底，同时提取抗泛黄感知亮度通道：
// Y = 0.2126*R + 0.7152*G + 0.0722*B（低蓝通道权重天然压制古籍黄纸与水渍底噪，同时保留黑墨与朱砂印章）
cv::Mat readPerceptualLightness8U(const core::PaintDevice& device, const QSize& size)
{
    const int w = size.width();
    const int h = size.height();
    cv::Mat gray(h, w, CV_8UC1);

    constexpr int kBandH = 256;
    std::vector<std::uint8_t> bandBuf(static_cast<std::size_t>(w) * static_cast<std::size_t>(kBandH) * 4U);

    for (int y0 = 0; y0 < h; y0 += kBandH) {
        const int curH = std::min(kBandH, h - y0);
        device.readRect(QRect(0, y0, w, curH), bandBuf.data(), w * 4);

        for (int row = 0; row < curH; ++row) {
            const std::uint8_t* src = bandBuf.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(w) * 4U;
            std::uint8_t* dst = gray.ptr<std::uint8_t>(y0 + row);
            for (int x = 0; x < w; ++x) {
                const int a = static_cast<int>(src[x * 4 + 3]);
                int r = 255;
                int g = 255;
                int b = 255;
                if (a == 255) {
                    r = static_cast<int>(src[x * 4 + 0]);
                    g = static_cast<int>(src[x * 4 + 1]);
                    b = static_cast<int>(src[x * 4 + 2]);
                } else if (a > 0) {
                    const int invA = 255 - a;
                    r = std::clamp(static_cast<int>(src[x * 4 + 0]) + (255 * invA + 127) / 255, 0, 255);
                    g = std::clamp(static_cast<int>(src[x * 4 + 1]) + (255 * invA + 127) / 255, 0, 255);
                    b = std::clamp(static_cast<int>(src[x * 4 + 2]) + (255 * invA + 127) / 255, 0, 255);
                }
                // 整数定点近似：0.2126*R + 0.7152*G + 0.0722*B（218 + 732 + 74 = 1024）
                const int luma = (218 * r + 732 * g + 74 * b + 512) >> 10;
                dst[x] = static_cast<std::uint8_t>(std::clamp(luma, 0, 255));
            }
        }
    }
    return gray;
}

std::shared_ptr<core::PaintDevice> writeGray8UToDevice(const cv::Mat& gray)
{
    auto dev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    if (gray.empty()) {
        return dev;
    }

    const int w = gray.cols;
    const int h = gray.rows;
    const int tilesX = (w + core::kTileSize - 1) / core::kTileSize;
    const int tilesY = (h + core::kTileSize - 1) / core::kTileSize;
    dev->reserveTiles(static_cast<std::size_t>(tilesX) * static_cast<std::size_t>(tilesY));

    constexpr int kBandH = 256;
    std::vector<std::uint8_t> bandBuf(static_cast<std::size_t>(w) * static_cast<std::size_t>(kBandH) * 4U);

    for (int y0 = 0; y0 < h; y0 += kBandH) {
        const int curH = std::min(kBandH, h - y0);
        for (int row = 0; row < curH; ++row) {
            const std::uint8_t* src = gray.ptr<std::uint8_t>(y0 + row);
            std::uint8_t* dst = bandBuf.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(w) * 4U;
            for (int x = 0; x < w; ++x) {
                const std::uint8_t v = src[x];
                dst[x * 4 + 0] = v;
                dst[x * 4 + 1] = v;
                dst[x * 4 + 2] = v;
                dst[x * 4 + 3] = 255;
            }
        }
        dev->writeRect(QRect(0, y0, w, curH), bandBuf.data(), w * 4);
    }
    return dev;
}

float percentileFromHist(const std::array<std::uint64_t, 256>& hist, std::uint64_t total, double q)
{
    if (total == 0U) {
        return 0.0f;
    }
    const double clampedQ = std::clamp(q, 0.0, 1.0);
    const std::uint64_t target = static_cast<std::uint64_t>(std::floor(clampedQ * static_cast<double>(total - 1U)));
    std::uint64_t acc = 0U;
    for (int v = 0; v < 256; ++v) {
        acc += hist[static_cast<std::size_t>(v)];
        if (acc > target) {
            return static_cast<float>(v);
        }
    }
    return 255.0f;
}

// 在低分辨率下估算平滑纸面光照背景场，并对深黑区域实施保底保护以防粗边框或浓墨块被漂白镂空
cv::Mat estimatePaperBackground8U(const cv::Mat& gray)
{
    const int w = gray.cols;
    const int h = gray.rows;
    const int maxDim = std::max(w, h);
    constexpr int kWorkMaxDim = 640;

    cv::Mat work;
    if (maxDim > kWorkMaxDim) {
        const double sc = static_cast<double>(kWorkMaxDim) / static_cast<double>(maxDim);
        const int workW = std::max(16, static_cast<int>(std::lround(w * sc)));
        const int workH = std::max(16, static_cast<int>(std::lround(h * sc)));
        cv::resize(gray, work, cv::Size(workW, workH), 0.0, 0.0, cv::INTER_AREA);
    } else {
        work = gray;
    }

    // 结构元半径取短边的 ~2.4%，保证大于常见汉字笔画粗细，可将笔画闭合进周边纸面
    const int shortSide = std::min(work.cols, work.rows);
    const int morphRadius = std::clamp(static_cast<int>(std::lround(shortSide * 0.024)), 5, 21);
    const int ksize = morphRadius * 2 + 1;
    const cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(ksize, ksize));

    cv::Mat closed;
    cv::morphologyEx(work, closed, cv::MORPH_CLOSE, kernel, cv::Point(-1, -1), 1, cv::BORDER_REPLICATE);

    // 两次轻量高斯平滑消除形态学分块边界，得到平滑连续的纸面光照场
    cv::Mat bgSmall;
    const double sigma = std::max(2.0, static_cast<double>(morphRadius) * 0.9);
    cv::GaussianBlur(closed, bgSmall, cv::Size(0, 0), sigma, sigma, cv::BORDER_REPLICATE);

    // 统计全局纸底亮度（取 85 分位）并设置保护下限，防止粗黑边框或深色木桌背景被归一化误漂白
    std::array<std::uint64_t, 256> bgHist{};
    const std::uint64_t smallTotal = static_cast<std::uint64_t>(bgSmall.rows) * static_cast<std::uint64_t>(bgSmall.cols);
    for (int y = 0; y < bgSmall.rows; ++y) {
        const std::uint8_t* ptr = bgSmall.ptr<std::uint8_t>(y);
        for (int x = 0; x < bgSmall.cols; ++x) {
            ++bgHist[ptr[x]];
        }
    }
    const float globalPaper = percentileFromHist(bgHist, smallTotal, 0.85);
    const std::uint8_t bgFloor = static_cast<std::uint8_t>(
        std::clamp(std::lround(std::max(56.0f, globalPaper * 0.48f)), 48L, 220L));
    cv::max(bgSmall, bgFloor, bgSmall);

    if (bgSmall.size() == gray.size()) {
        return bgSmall;
    }
    cv::Mat bgFull;
    cv::resize(bgSmall, bgFull, gray.size(), 0.0, 0.0, cv::INTER_LINEAR);
    return bgFull;
}

// 背景除法归一化：消除光照梯度与纸色发黄，纸底收敛到接近 255，墨迹按局部反射率保留
cv::Mat divideNormalize8U(const cv::Mat& gray, const cv::Mat& bg)
{
    cv::Mat norm(gray.rows, gray.cols, CV_8UC1);
    for (int y = 0; y < gray.rows; ++y) {
        const std::uint8_t* gRow = gray.ptr<std::uint8_t>(y);
        const std::uint8_t* bRow = bg.ptr<std::uint8_t>(y);
        std::uint8_t* outRow = norm.ptr<std::uint8_t>(y);
        for (int x = 0; x < gray.cols; ++x) {
            const int g = static_cast<int>(gRow[x]);
            const int b = std::max(1, static_cast<int>(bRow[x]));
            const int val = (g * 255 + (b >> 1)) / b;
            outRow[x] = static_cast<std::uint8_t>(std::min(255, val));
        }
    }
    return norm;
}

// 自适应扫描色阶 + 柔边 S 曲线映射：纸底纯白(255)、墨迹乌黑(0)、笔画边缘平滑抗锯齿
void applyAdaptiveScanToneCurve(cv::Mat& img)
{
    std::array<std::uint64_t, 256> hist{};
    const std::uint64_t total = static_cast<std::uint64_t>(img.rows) * static_cast<std::uint64_t>(img.cols);
    for (int y = 0; y < img.rows; ++y) {
        const std::uint8_t* ptr = img.ptr<std::uint8_t>(y);
        for (int x = 0; x < img.cols; ++x) {
            ++hist[ptr[x]];
        }
    }

    // 1. 估算背景纸面中位数与稳健标准差（MAD），将纸纤维纹路与轻度泛黄干净推至纯白
    std::uint64_t paperCount = 0U;
    for (int v = 190; v < 256; ++v) {
        paperCount += hist[static_cast<std::size_t>(v)];
    }

    float whitePt = 224.0f;
    if (paperCount * 10U >= total) {
        const std::uint64_t halfPaper = paperCount / 2U;
        std::uint64_t acc = 0U;
        int paperMed = 250;
        for (int v = 190; v < 256; ++v) {
            acc += hist[static_cast<std::size_t>(v)];
            if (acc > halfPaper) {
                paperMed = v;
                break;
            }
        }

        std::array<std::uint64_t, 256> absDevHist{};
        for (int v = 190; v < 256; ++v) {
            const int d = std::abs(v - paperMed);
            absDevHist[static_cast<std::size_t>(d)] += hist[static_cast<std::size_t>(v)];
        }
        acc = 0U;
        int mad = 4;
        for (int d = 0; d < 256; ++d) {
            acc += absDevHist[static_cast<std::size_t>(d)];
            if (acc > halfPaper) {
                mad = d;
                break;
            }
        }
        const float paperSigma = std::clamp(static_cast<float>(mad) * 1.4826f, 4.0f, 18.0f);
        whitePt = std::clamp(static_cast<float>(paperMed) - 2.4f * paperSigma, 188.0f, 236.0f);
    }

    // 2. 估算墨迹黑点：对明显低于纸底的墨迹像素取约 30% 分位，兼顾浓墨压实与淡墨清晰度
    const int inkUpper = std::max(32, static_cast<int>(std::floor(whitePt)) - 24);
    std::uint64_t inkCount = 0U;
    for (int v = 0; v <= inkUpper; ++v) {
        inkCount += hist[static_cast<std::size_t>(v)];
    }

    float blackPt = 92.0f;
    if (inkCount * 250U >= total) {
        const std::uint64_t target = static_cast<std::uint64_t>(std::floor(static_cast<double>(inkCount - 1U) * 0.30));
        std::uint64_t acc = 0U;
        int inkP30 = 92;
        for (int v = 0; v <= inkUpper; ++v) {
            acc += hist[static_cast<std::size_t>(v)];
            if (acc > target) {
                inkP30 = v;
                break;
            }
        }
        blackPt = std::clamp(static_cast<float>(inkP30) + 12.0f, 52.0f, 132.0f);
    }
    blackPt = std::min(blackPt, whitePt - 56.0f);

    // 3. 构建 256 项 LUT：低于 blackPt 全黑，高于 whitePt 全白，中间段偏墨伽马 + 平滑 S 曲线
    std::array<std::uint8_t, 256> lut{};
    const float span = std::max(1.0f, whitePt - blackPt);
    for (int v = 0; v < 256; ++v) {
        if (static_cast<float>(v) <= blackPt) {
            lut[static_cast<std::size_t>(v)] = 0;
        } else if (static_cast<float>(v) >= whitePt) {
            lut[static_cast<std::size_t>(v)] = 255;
        } else {
            const float t = (static_cast<float>(v) - blackPt) / span;
            const float g = std::pow(t, 1.32f);
            const float s = g * g * (3.0f - 2.0f * g);
            const float blended = 0.30f * g + 0.70f * s;
            lut[static_cast<std::size_t>(v)] = static_cast<std::uint8_t>(
                std::clamp(static_cast<int>(std::lround(blended * 255.0f)), 0, 255));
        }
    }

    for (int y = 0; y < img.rows; ++y) {
        std::uint8_t* ptr = img.ptr<std::uint8_t>(y);
        for (int x = 0; x < img.cols; ++x) {
            ptr[x] = lut[ptr[x]];
        }
    }
}

// 清理纸面微小孤立黑点（灰尘、纤维杂点），按图像尺寸保守设定面积阈值，绝不误伤标点与细笔画
void removeTinyIsolatedSpecks(cv::Mat& img)
{
    const int minSide = std::min(img.cols, img.rows);
    const int maxSpeckArea = std::clamp(static_cast<int>(std::lround((minSide / 600.0) * (minSide / 600.0) * 2.0)), 1, 8);
    const int maxSpeckDim = std::clamp(static_cast<int>(std::lround(minSide / 350.0)), 2, 4);

    cv::Mat darkMask;
    cv::threshold(img, darkMask, 215, 255, cv::THRESH_BINARY_INV);

    cv::Mat labels;
    cv::Mat stats;
    cv::Mat centroids;
    const int numLabels = cv::connectedComponentsWithStats(darkMask, labels, stats, centroids, 8, CV_32S);
    if (numLabels <= 1) {
        return;
    }

    std::vector<std::uint8_t> removeFlag(static_cast<std::size_t>(numLabels), 0U);
    bool anyToRemove = false;
    for (int lbl = 1; lbl < numLabels; ++lbl) {
        const int area = stats.at<int>(lbl, cv::CC_STAT_AREA);
        const int bw = stats.at<int>(lbl, cv::CC_STAT_WIDTH);
        const int bh = stats.at<int>(lbl, cv::CC_STAT_HEIGHT);
        if (area <= maxSpeckArea && bw <= maxSpeckDim && bh <= maxSpeckDim) {
            removeFlag[static_cast<std::size_t>(lbl)] = 1U;
            anyToRemove = true;
        }
    }
    if (!anyToRemove) {
        return;
    }

    for (int y = 0; y < img.rows; ++y) {
        const int* lRow = labels.ptr<int>(y);
        std::uint8_t* outRow = img.ptr<std::uint8_t>(y);
        for (int x = 0; x < img.cols; ++x) {
            const int lbl = lRow[x];
            if (lbl > 0 && removeFlag[static_cast<std::size_t>(lbl)] != 0U) {
                outRow[x] = 255;
            }
        }
    }
}

void applyGentleUnsharpMask(cv::Mat& img)
{
    cv::Mat blurred;
    cv::GaussianBlur(img, blurred, cv::Size(0, 0), 0.85, 0.85, cv::BORDER_REPLICATE);

    constexpr float kAmount = 0.28f;
    for (int y = 0; y < img.rows; ++y) {
        std::uint8_t* dst = img.ptr<std::uint8_t>(y);
        const std::uint8_t* blurRow = blurred.ptr<std::uint8_t>(y);
        for (int x = 0; x < img.cols; ++x) {
            const float orig = static_cast<float>(dst[x]);
            const float diff = orig - static_cast<float>(blurRow[x]);
            const int sharpened = static_cast<int>(std::lround(orig + kAmount * diff));
            dst[x] = static_cast<std::uint8_t>(std::clamp(sharpened, 0, 255));
        }
    }
}

} // namespace

BookBwScanResult runBookBlackWhiteScan(
    const core::PaintDevice& srcDevice,
    const QSize& srcSize,
    const BookBwScanOptions& options,
    const BookScanProgressFn& progressFn,
    const std::atomic<bool>* cancelFlag)
{
    BookBwScanResult result;
    auto report = [&](const QString& stage, double frac) {
        if (progressFn) {
            progressFn(stage, std::clamp(frac, 0.0, 1.0));
        }
    };

    if (!srcSize.isValid() || srcSize.width() < 2 || srcSize.height() < 2) {
        result.errorMessage = QStringLiteral("图像尺寸过小，无法转换为黑白扫描图。");
        return result;
    }
    if (isCancelled(cancelFlag)) {
        result.cancelled = true;
        result.errorMessage = QStringLiteral("已取消黑白扫描转换。");
        return result;
    }

    report(QStringLiteral("正在读取当前书页像素..."), 0.10);
    cv::Mat gray = readPerceptualLightness8U(srcDevice, srcSize);
    if (isCancelled(cancelFlag)) {
        result.cancelled = true;
        result.errorMessage = QStringLiteral("已取消黑白扫描转换。");
        return result;
    }

    // 轻度保边预滤波（仅轻微抑制高频纸纹与传感器噪点，保留细笔画）
    report(QStringLiteral("正在估算纸面光照与消除发黄阴影..."), 0.30);
    cv::Mat denoised;
    cv::GaussianBlur(gray, denoised, cv::Size(3, 3), 0.55, 0.55, cv::BORDER_REPLICATE);
    const cv::Mat bg = estimatePaperBackground8U(denoised);
    if (isCancelled(cancelFlag)) {
        result.cancelled = true;
        result.errorMessage = QStringLiteral("已取消黑白扫描转换。");
        return result;
    }

    report(QStringLiteral("正在漂白纸底并增强墨迹对比度..."), 0.55);
    cv::Mat scanned = divideNormalize8U(denoised, bg);
    applyAdaptiveScanToneCurve(scanned);
    if (isCancelled(cancelFlag)) {
        result.cancelled = true;
        result.errorMessage = QStringLiteral("已取消黑白扫描转换。");
        return result;
    }

    if (options.despeckle) {
        report(QStringLiteral("正在清理纸面杂点..."), 0.72);
        removeTinyIsolatedSpecks(scanned);
    }
    if (isCancelled(cancelFlag)) {
        result.cancelled = true;
        result.errorMessage = QStringLiteral("已取消黑白扫描转换。");
        return result;
    }

    if (options.sharpen) {
        report(QStringLiteral("正在锐化文字笔画..."), 0.84);
        applyGentleUnsharpMask(scanned);
    }
    if (isCancelled(cancelFlag)) {
        result.cancelled = true;
        result.errorMessage = QStringLiteral("已取消黑白扫描转换。");
        return result;
    }

    report(QStringLiteral("正在写入黑白扫描结果..."), 0.92);
    result.outputDevice = writeGray8UToDevice(scanned);
    result.outputSize = srcSize;
    result.ok = (result.outputDevice != nullptr);
    result.summary = QStringLiteral("已转换为高对比黑白扫描图（去泛黄/阴影增强）。");
    report(QStringLiteral("黑白扫描转换完成"), 1.0);
    return result;
}

} // namespace yh::algo
