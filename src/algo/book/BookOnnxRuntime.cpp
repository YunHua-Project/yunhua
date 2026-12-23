#include "algo/book/BookOnnxRuntime.h"

#include "core/Tile.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <opencv2/core/utils/logger.hpp>
#include <opencv2/dnn.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace yh::algo::book_algo {

namespace {

constexpr float kMean[3] = {0.485f, 0.456f, 0.406f};
constexpr float kStd[3] = {0.229f, 0.224f, 0.225f};

struct CachedNetEntry {
    std::mutex runMutex;
    cv::dnn::Net net;
    bool failed = false;
};

std::mutex g_poolMutex;
std::unordered_map<std::string, std::shared_ptr<CachedNetEntry>> g_netPool;

QString findModelFile(const QString& fileName)
{
    QStringList searchDirs;
    const QString envDir = qEnvironmentVariable("YH_MODELS_DIR");
    if (!envDir.isEmpty()) {
        searchDirs.append(envDir);
    }
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        searchDirs.append(QDir(appDir).filePath(QStringLiteral("models")));
        searchDirs.append(QDir(appDir).filePath(QStringLiteral("../models")));
        searchDirs.append(QDir(appDir).filePath(QStringLiteral("../../resources/models")));
        searchDirs.append(QDir(appDir).filePath(QStringLiteral("../../../resources/models")));
    }
    searchDirs.append(QDir::current().filePath(QStringLiteral("resources/models")));
    searchDirs.append(QDir::current().filePath(QStringLiteral("models")));

    for (const QString& dir : searchDirs) {
        const QString cand = QDir(dir).filePath(fileName);
        if (QFileInfo::exists(cand) && QFileInfo(cand).isFile()) {
            return QFileInfo(cand).canonicalFilePath();
        }
    }
    return {};
}

std::shared_ptr<CachedNetEntry> acquireCachedNet(const QString& modelPath)
{
    if (modelPath.isEmpty() || !QFileInfo::exists(modelPath)) {
        return nullptr;
    }
    const QString canon = QFileInfo(modelPath).canonicalFilePath();
    const std::string key = (canon.isEmpty() ? modelPath : canon).toStdString();

    std::lock_guard<std::mutex> lock(g_poolMutex);
    auto it = g_netPool.find(key);
    if (it != g_netPool.end()) {
        return it->second->failed ? nullptr : it->second;
    }

    auto entry = std::make_shared<CachedNetEntry>();
    QFile f(canon.isEmpty() ? modelPath : canon);
    if (!f.open(QIODevice::ReadOnly)) {
        entry->failed = true;
        g_netPool.emplace(key, entry);
        return nullptr;
    }
    const QByteArray bytes = f.readAll();
    if (bytes.isEmpty()) {
        entry->failed = true;
        g_netPool.emplace(key, entry);
        return nullptr;
    }

    try {
        // 静默 OpenCV ONNX 导入阶段逐节点 INFO 日志，仅保留警告与错误
        static std::once_flag s_logOnce;
        std::call_once(s_logOnce, []() {
            cv::utils::logging::setLogLevel(cv::utils::logging::LOG_LEVEL_WARNING);
        });
        // 使用字节缓冲加载 ONNX，避免 Windows 中文路径 ANSI fopen 失败
        entry->net = cv::dnn::readNetFromONNX(bytes.constData(), static_cast<std::size_t>(bytes.size()));
        entry->net.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
        entry->net.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
        entry->failed = entry->net.empty();
    } catch (...) {
        entry->failed = true;
    }

    g_netPool.emplace(key, entry);
    return entry->failed ? nullptr : entry;
}

cv::Mat premulRgbaToRgb8Flat(const std::vector<std::uint8_t>& premul, int w, int h, std::uint8_t bgGray)
{
    cv::Mat rgb(h, w, CV_8UC3);
    const int bg = static_cast<int>(bgGray);
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* srcRow = premul.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4U;
        cv::Vec3b* dstRow = rgb.ptr<cv::Vec3b>(y);
        for (int x = 0; x < w; ++x) {
            const int a = static_cast<int>(srcRow[x * 4 + 3]);
            if (a == 255) {
                dstRow[x] = cv::Vec3b(srcRow[x * 4 + 0], srcRow[x * 4 + 1], srcRow[x * 4 + 2]);
            } else if (a == 0) {
                dstRow[x] = cv::Vec3b(bgGray, bgGray, bgGray);
            } else {
                const int invA = 255 - a;
                const auto comp = [bg, invA](std::uint8_t c) noexcept {
                    return static_cast<std::uint8_t>(std::clamp(static_cast<int>(c) + (bg * invA + 127) / 255, 0, 255));
                };
                dstRow[x] = cv::Vec3b(comp(srcRow[x * 4 + 0]), comp(srcRow[x * 4 + 1]), comp(srcRow[x * 4 + 2]));
            }
        }
    }
    return rgb;
}

} // namespace

QString resolveDefaultDetModelPath()
{
    return findModelFile(QStringLiteral("ch_PP-OCRv5_mobile_det.onnx"));
}

QString resolveDefaultFlattenerModelDir()
{
    const QString manifest = findModelFile(QStringLiteral("flattener/manifest.json"));
    if (manifest.isEmpty()) {
        return {};
    }
    return QFileInfo(manifest).absolutePath();
}

cv::Mat readDeviceAsRgb8(
    const core::PaintDevice& device,
    const QSize& imageSize,
    int maxEdge,
    std::uint8_t bgGray)
{
    if (!imageSize.isValid() || imageSize.isEmpty()) {
        return {};
    }
    const int w = imageSize.width();
    const int h = imageSize.height();
    int aw = w;
    int ah = h;
    if (maxEdge > 0 && std::max(w, h) > maxEdge) {
        const double sc = static_cast<double>(maxEdge) / static_cast<double>(std::max(w, h));
        aw = std::max(1, static_cast<int>(std::lround(w * sc)));
        ah = std::max(1, static_cast<int>(std::lround(h * sc)));
    }
    return readDeviceAsExactRgb8(device, imageSize, aw, ah, bgGray);
}

cv::Mat readDeviceAsExactRgb8(
    const core::PaintDevice& device,
    const QSize& imageSize,
    int targetW,
    int targetH,
    std::uint8_t bgGray)
{
    if (!imageSize.isValid() || imageSize.isEmpty() || targetW <= 0 || targetH <= 0) {
        return {};
    }
    const int w = imageSize.width();
    const int h = imageSize.height();
    std::vector<std::uint8_t> premul(static_cast<std::size_t>(targetW) * static_cast<std::size_t>(targetH) * 4U, 0);
    if (targetW == w && targetH == h) {
        device.readRect(QRect(0, 0, w, h), premul.data(), targetW * 4);
    } else {
        device.renderThumbnailRgba8(QRect(0, 0, w, h), targetW, targetH, premul.data(), targetW * 4);
    }
    return premulRgbaToRgb8Flat(premul, targetW, targetH, bgGray);
}

cv::Mat readDeviceAsRgba8Premul(
    const core::PaintDevice& device,
    const QSize& imageSize)
{
    if (!imageSize.isValid() || imageSize.isEmpty()) {
        return {};
    }
    cv::Mat out(imageSize.height(), imageSize.width(), CV_8UC4);
    device.readRect(QRect(0, 0, imageSize.width(), imageSize.height()), out.data, static_cast<int>(out.step));
    return out;
}

std::shared_ptr<core::PaintDevice> writeRgba8PremulToDevice(const cv::Mat& rgba8)
{
    auto dev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    if (rgba8.empty() || rgba8.type() != CV_8UC4) {
        return dev;
    }
    const int w = rgba8.cols;
    const int h = rgba8.rows;
    const int tilesX = (w + core::kTileSize - 1) / core::kTileSize;
    const int tilesY = (h + core::kTileSize - 1) / core::kTileSize;
    dev->reserveTiles(static_cast<std::size_t>(tilesX) * static_cast<std::size_t>(tilesY));

    constexpr int kBandH = 256;
    std::vector<std::uint8_t> band(static_cast<std::size_t>(w) * kBandH * 4U);
    for (int y0 = 0; y0 < h; y0 += kBandH) {
        const int curH = std::min(kBandH, h - y0);
        for (int r = 0; r < curH; ++r) {
            const std::uint8_t* srcRow = rgba8.ptr<std::uint8_t>(y0 + r);
            std::uint8_t* dstRow = band.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(w) * 4U;
            std::memcpy(dstRow, srcRow, static_cast<std::size_t>(w) * 4U);
            for (int x = 0; x < w; ++x) {
                std::uint8_t* p = dstRow + static_cast<std::size_t>(x) * 4U;
                const std::uint8_t a = p[3];
                if (p[0] > a) p[0] = a;
                if (p[1] > a) p[1] = a;
                if (p[2] > a) p[2] = a;
            }
        }
        dev->writeRect(QRect(0, y0, w, curH), band.data(), w * 4);
    }
    return dev;
}

bool inferTextProbAtScale(
    const cv::Mat& srcRgb8,
    int maxSide,
    const QString& detModelPath,
    cv::Mat& outProb32F,
    int& outTw,
    int& outTh)
{
    if (srcRgb8.empty() || srcRgb8.type() != CV_8UC3) {
        return false;
    }
    const QString resolved = detModelPath.isEmpty() ? resolveDefaultDetModelPath() : detModelPath;
    auto entry = acquireCachedNet(resolved);
    if (!entry) {
        return false;
    }

    const int srcW = srcRgb8.cols;
    const int srcH = srcRgb8.rows;
    const double scale = std::min(1.0, static_cast<double>(maxSide) / static_cast<double>(std::max(srcW, srcH)));
    const int tw = std::max(32, static_cast<int>(std::lround((srcW * scale) / 32.0)) * 32);
    const int th = std::max(32, static_cast<int>(std::lround((srcH * scale) / 32.0)) * 32);

    cv::Mat resized;
    if (srcW == tw && srcH == th) {
        resized = srcRgb8;
    } else {
        cv::resize(srcRgb8, resized, cv::Size(tw, th), 0.0, 0.0, (tw < srcW) ? cv::INTER_AREA : cv::INTER_LINEAR);
    }

    // PaddleOCR 检测模型标准输入：BGR 通道 + ImageNet 均值方差归一化 + NCHW 排布
    const int dims[4] = {1, 3, th, tw};
    cv::Mat blob(4, dims, CV_32F);
    float* bPlane = blob.ptr<float>(0, 0);
    float* gPlane = blob.ptr<float>(0, 1);
    float* rPlane = blob.ptr<float>(0, 2);

    for (int y = 0; y < th; ++y) {
        const cv::Vec3b* row = resized.ptr<cv::Vec3b>(y);
        const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(tw);
        for (int x = 0; x < tw; ++x) {
            const float r = static_cast<float>(row[x][0]) / 255.0f;
            const float g = static_cast<float>(row[x][1]) / 255.0f;
            const float b = static_cast<float>(row[x][2]) / 255.0f;
            bPlane[rowOff + static_cast<std::size_t>(x)] = (b - kMean[0]) / kStd[0];
            gPlane[rowOff + static_cast<std::size_t>(x)] = (g - kMean[1]) / kStd[1];
            rPlane[rowOff + static_cast<std::size_t>(x)] = (r - kMean[2]) / kStd[2];
        }
    }

    cv::Mat rawOut;
    try {
        std::lock_guard<std::mutex> lock(entry->runMutex);
        entry->net.setInput(blob);
        rawOut = entry->net.forward();
    } catch (...) {
        return false;
    }

    if (rawOut.empty() || rawOut.total() != static_cast<std::size_t>(tw) * static_cast<std::size_t>(th)) {
        return false;
    }
    cv::Mat cont = rawOut.isContinuous() ? rawOut : rawOut.clone();
    outProb32F = cv::Mat(th, tw, CV_32FC1);
    std::memcpy(outProb32F.data, cont.data, static_cast<std::size_t>(tw) * static_cast<std::size_t>(th) * sizeof(float));
    outTw = tw;
    outTh = th;
    return true;
}

bool inferTextProbabilityMap(
    const cv::Mat& srcRgb8,
    int targetW,
    int targetH,
    const QString& detModelPath,
    cv::Mat& outProb32F,
    int maxSide)
{
    cv::Mat rawProb;
    int tw = 0;
    int th = 0;
    if (!inferTextProbAtScale(srcRgb8, maxSide, detModelPath, rawProb, tw, th)) {
        return false;
    }
    if (tw == targetW && th == targetH) {
        outProb32F = std::move(rawProb);
        return true;
    }
    cv::resize(rawProb, outProb32F, cv::Size(targetW, targetH), 0.0, 0.0, cv::INTER_LINEAR);
    return true;
}

} // namespace yh::algo::book_algo
