#include "algo/matting/AiMattingRuntime.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <onnxruntime_cxx_api.h>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace yh::algo::matting {

namespace {

constexpr int kSamInputSize = 1024;
constexpr float kSamPixelMean[3] = {123.675f, 116.28f, 103.53f};
constexpr float kSamPixelStd[3] = {58.395f, 57.12f, 57.375f};

QString findMattingModelFile(const QString& fileName)
{
    QStringList searchDirs;
    const QString envDir = qEnvironmentVariable("YH_MODELS_DIR");
    if (!envDir.isEmpty()) {
        searchDirs.append(QDir(envDir).filePath(QStringLiteral("matting")));
        searchDirs.append(envDir);
    }
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        searchDirs.append(QDir(appDir).filePath(QStringLiteral("models/matting")));
        searchDirs.append(QDir(appDir).filePath(QStringLiteral("../models/matting")));
        searchDirs.append(QDir(appDir).filePath(QStringLiteral("../../resources/models/matting")));
        searchDirs.append(QDir(appDir).filePath(QStringLiteral("../../../resources/models/matting")));
    }
    searchDirs.append(QDir::current().filePath(QStringLiteral("resources/models/matting")));
    searchDirs.append(QDir::current().filePath(QStringLiteral("models/matting")));

    for (const QString& dir : searchDirs) {
        const QString cand = QDir(dir).filePath(fileName);
        if (QFileInfo::exists(cand) && QFileInfo(cand).isFile()) {
            return QFileInfo(cand).canonicalFilePath();
        }
    }
    return {};
}

Ort::Env& sharedMattingOrtEnv()
{
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "yunhua_matting");
    return env;
}

struct CachedSessionEntry {
    std::mutex runMutex;
    std::unique_ptr<Ort::Session> session;
    Ort::MemoryInfo memInfo{Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault)};
};

std::mutex g_sessionPoolMutex;
std::unordered_map<std::string, std::shared_ptr<CachedSessionEntry>> g_sessionPool;

std::shared_ptr<CachedSessionEntry> acquireOrtSession(const QString& modelPath, QString* errorOut)
{
    if (modelPath.isEmpty() || !QFileInfo::exists(modelPath)) {
        if (errorOut) {
            *errorOut = QStringLiteral("未找到 AI 智能抠图模型文件，请检查 models/matting 目录。");
        }
        return nullptr;
    }

    const QString canon = QFileInfo(modelPath).canonicalFilePath();
    const std::string key = (canon.isEmpty() ? modelPath : canon).toStdString();

    {
        std::lock_guard<std::mutex> lock(g_sessionPoolMutex);
        auto it = g_sessionPool.find(key);
        if (it != g_sessionPool.end() && it->second && it->second->session) {
            return it->second;
        }
    }

    QFile file(canon.isEmpty() ? modelPath : canon);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorOut) {
            *errorOut = QStringLiteral("无法读取 AI 抠图模型文件：%1").arg(QFileInfo(modelPath).fileName());
        }
        return nullptr;
    }
    const QByteArray bytes = file.readAll();
    if (bytes.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("AI 抠图模型文件为空或已损坏：%1").arg(QFileInfo(modelPath).fileName());
        }
        return nullptr;
    }

    Ort::SessionOptions opts;
    const unsigned int hw = std::max(1U, std::thread::hardware_concurrency());
    opts.SetIntraOpNumThreads(static_cast<int>(std::min(hw, 8U)));
    opts.SetInterOpNumThreads(1);
    opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);

    auto entry = std::make_shared<CachedSessionEntry>();
    try {
        // 使用内存缓冲加载 ONNX，彻底规避 Windows 中文路径编码问题
        entry->session = std::make_unique<Ort::Session>(
            sharedMattingOrtEnv(),
            bytes.constData(),
            static_cast<std::size_t>(bytes.size()),
            opts);
    } catch (const Ort::Exception& ex) {
        if (errorOut) {
            *errorOut = QStringLiteral("AI 抠图模型初始化失败：%1").arg(QString::fromUtf8(ex.what()));
        }
        return nullptr;
    } catch (const std::exception& ex) {
        if (errorOut) {
            *errorOut = QStringLiteral("AI 抠图模型初始化失败：%1").arg(QString::fromUtf8(ex.what()));
        }
        return nullptr;
    }

    std::lock_guard<std::mutex> lock(g_sessionPoolMutex);
    g_sessionPool[key] = entry;
    return entry;
}

} // namespace

QString resolveDefaultEdgeSamEncoderPath()
{
    return findMattingModelFile(QStringLiteral("edge_sam_3x_encoder.onnx"));
}

QString resolveDefaultEdgeSamDecoderPath()
{
    return findMattingModelFile(QStringLiteral("edge_sam_3x_decoder.onnx"));
}

bool isInteractiveMattingModelReady(QString* missingReasonOut)
{
    const QString enc = resolveDefaultEdgeSamEncoderPath();
    const QString dec = resolveDefaultEdgeSamDecoderPath();
    if (enc.isEmpty() || dec.isEmpty()) {
        if (missingReasonOut) {
            *missingReasonOut = QStringLiteral("未检测到离线 EdgeSAM 抠图模型（edge_sam_3x_encoder/decoder.onnx）");
        }
        return false;
    }
    return true;
}

bool encodeInteractiveMattingRoi(
    const std::uint8_t* rgb8,
    const std::uint8_t* validAlpha8,
    int workingW,
    int workingH,
    const QRect& roiCanvasRect,
    MattingEncodedRoi& outEncoded,
    QString* errorOut,
    const QString& encoderPathOverride)
{
    outEncoded = {};
    if (!rgb8 || workingW <= 0 || workingH <= 0 || !roiCanvasRect.isValid() || roiCanvasRect.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("抠图编码输入区域无效。");
        }
        return false;
    }

    const QString encoderPath = encoderPathOverride.isEmpty()
        ? resolveDefaultEdgeSamEncoderPath()
        : encoderPathOverride;
    auto entry = acquireOrtSession(encoderPath, errorOut);
    if (!entry) {
        return false;
    }

    // 1. 保持长宽比缩放最长边至 1024（完全对齐 EdgeSAM 官方 Sam.preprocess 逻辑）
    const double scale = static_cast<double>(kSamInputSize) / static_cast<double>(std::max(workingW, workingH));
    const int resizedW = std::clamp(static_cast<int>(std::lround(workingW * scale)), 1, kSamInputSize);
    const int resizedH = std::clamp(static_cast<int>(std::lround(workingH * scale)), 1, kSamInputSize);

    cv::Mat srcRgb(workingH, workingW, CV_8UC3, const_cast<std::uint8_t*>(rgb8));
    cv::Mat resizedRgb;
    if (resizedW == workingW && resizedH == workingH) {
        resizedRgb = srcRgb;
    } else {
        const int interp = (resizedW < workingW || resizedH < workingH) ? cv::INTER_AREA : cv::INTER_LINEAR;
        cv::resize(srcRgb, resizedRgb, cv::Size(resizedW, resizedH), 0, 0, interp);
    }

    // 2. 先按 ImageNet/SAM 均值方差归一化有效区，再对右下补零至 1024x1024（严格对齐 sam.py preprocess）
    constexpr std::size_t kPlaneSize = static_cast<std::size_t>(kSamInputSize) * kSamInputSize;
    std::vector<float> inputChw(3U * kPlaneSize, 0.0f);
    float* planeR = inputChw.data();
    float* planeG = planeR + kPlaneSize;
    float* planeB = planeG + kPlaneSize;
    for (int y = 0; y < resizedH; ++y) {
        const cv::Vec3b* row = resizedRgb.ptr<cv::Vec3b>(y);
        const std::size_t rowOff = static_cast<std::size_t>(y) * kSamInputSize;
        for (int x = 0; x < resizedW; ++x) {
            planeR[rowOff + x] = (static_cast<float>(row[x][0]) - kSamPixelMean[0]) / kSamPixelStd[0];
            planeG[rowOff + x] = (static_cast<float>(row[x][1]) - kSamPixelMean[1]) / kSamPixelStd[1];
            planeB[rowOff + x] = (static_cast<float>(row[x][2]) - kSamPixelMean[2]) / kSamPixelStd[2];
        }
    }

    const std::array<std::int64_t, 4> inShape = {1, 3, kSamInputSize, kSamInputSize};
    constexpr const char* kInputNames[] = {"image"};
    constexpr const char* kOutputNames[] = {"image_embeddings"};

    try {
        Ort::Value inTensor = Ort::Value::CreateTensor<float>(
            entry->memInfo,
            inputChw.data(),
            inputChw.size(),
            inShape.data(),
            inShape.size());

        std::vector<Ort::Value> outputs;
        {
            std::lock_guard<std::mutex> runLock(entry->runMutex);
            outputs = entry->session->Run(
                Ort::RunOptions{nullptr},
                kInputNames,
                &inTensor,
                1,
                kOutputNames,
                1);
        }

        if (outputs.empty() || !outputs[0].IsTensor()) {
            if (errorOut) {
                *errorOut = QStringLiteral("AI 抠图编码器未返回有效特征张量。");
            }
            return false;
        }
        const auto info = outputs[0].GetTensorTypeAndShapeInfo();
        const std::size_t count = info.GetElementCount();
        constexpr std::size_t kExpectedEmb = 256U * 64U * 64U;
        if (count != kExpectedEmb) {
            if (errorOut) {
                *errorOut = QStringLiteral("AI 抠图编码特征维度不匹配（期望 %1，实际 %2）。")
                                .arg(static_cast<qulonglong>(kExpectedEmb))
                                .arg(static_cast<qulonglong>(count));
            }
            return false;
        }

        const float* embData = outputs[0].GetTensorData<float>();
        outEncoded.roiCanvasRect = roiCanvasRect;
        outEncoded.workingSize = QSize(workingW, workingH);
        outEncoded.resizedW = resizedW;
        outEncoded.resizedH = resizedH;
        outEncoded.embeddings.assign(embData, embData + kExpectedEmb);
        const std::size_t rgbBytes = static_cast<std::size_t>(workingW) * workingH * 3U;
        outEncoded.workingRgb8.assign(rgb8, rgb8 + rgbBytes);
        if (validAlpha8) {
            outEncoded.workingAlpha8.assign(validAlpha8, validAlpha8 + static_cast<std::size_t>(workingW) * workingH);
        } else {
            outEncoded.workingAlpha8.assign(static_cast<std::size_t>(workingW) * workingH, 255);
        }
        return true;
    } catch (const Ort::Exception& ex) {
        if (errorOut) {
            *errorOut = QStringLiteral("AI 抠图图像编码失败：%1").arg(QString::fromUtf8(ex.what()));
        }
        return false;
    } catch (const std::exception& ex) {
        if (errorOut) {
            *errorOut = QStringLiteral("AI 抠图图像编码失败：%1").arg(QString::fromUtf8(ex.what()));
        }
        return false;
    }
}

bool decodeInteractiveMattingPrompts(
    const MattingEncodedRoi& encoded,
    const MattingPromptSet& prompts,
    int maskVariant,
    std::vector<float>& outProb01,
    float* outScore,
    int* outSelectedVariant,
    QString* errorOut,
    const QString& decoderPathOverride)
{
    outProb01.clear();
    if (!encoded.isValid()) {
        if (errorOut) {
            *errorOut = QStringLiteral("图像编码缓存尚未就绪。");
        }
        return false;
    }
    if (prompts.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("请先框选或点击需要抠取的目标区域。");
        }
        return false;
    }

    const QString decoderPath = decoderPathOverride.isEmpty()
        ? resolveDefaultEdgeSamDecoderPath()
        : decoderPathOverride;
    auto entry = acquireOrtSession(decoderPath, errorOut);
    if (!entry) {
        return false;
    }

    const QRect roi = encoded.roiCanvasRect;
    const double scaleX = static_cast<double>(encoded.resizedW) / static_cast<double>(roi.width());
    const double scaleY = static_cast<double>(encoded.resizedH) / static_cast<double>(roi.height());

    auto mapX = [&](double canvasX) -> float {
        const double local = (canvasX - static_cast<double>(roi.left())) * scaleX;
        return static_cast<float>(std::clamp(local, 0.0, static_cast<double>(encoded.resizedW - 1)));
    };
    auto mapY = [&](double canvasY) -> float {
        const double local = (canvasY - static_cast<double>(roi.top())) * scaleY;
        return static_cast<float>(std::clamp(local, 0.0, static_cast<double>(encoded.resizedH - 1)));
    };

    std::vector<float> pointCoords;
    std::vector<float> pointLabels;
    pointCoords.reserve((prompts.points.size() + 3U) * 2U);
    pointLabels.reserve(prompts.points.size() + 3U);

    // 1. 先写入点提示（正点=1.0, 负点=0.0）
    for (const MattingPointPrompt& pt : prompts.points) {
        pointCoords.push_back(mapX(pt.canvasPos.x()));
        pointCoords.push_back(mapY(pt.canvasPos.y()));
        pointLabels.push_back(pt.positive ? 1.0f : 0.0f);
    }

    // 2. 若有边界框，写入左上角(2.0)与右下角(3.0)；若无边界框，遵循 SAM PromptEncoder 约定追加一个哨兵点(0,0,-1)
    bool hasBox = false;
    if (prompts.boxCanvas.isValid() && !prompts.boxCanvas.isEmpty()) {
        const QRect clippedBox = prompts.boxCanvas.intersected(roi);
        if (clippedBox.isValid() && !clippedBox.isEmpty()) {
            hasBox = true;
            const float x1 = mapX(static_cast<double>(clippedBox.left()));
            const float y1 = mapY(static_cast<double>(clippedBox.top()));
            const float x2 = static_cast<float>(std::clamp(
                (static_cast<double>(clippedBox.right() + 1) - static_cast<double>(roi.left())) * scaleX,
                0.0,
                static_cast<double>(encoded.resizedW)));
            const float y2 = static_cast<float>(std::clamp(
                (static_cast<double>(clippedBox.bottom() + 1) - static_cast<double>(roi.top())) * scaleY,
                0.0,
                static_cast<double>(encoded.resizedH)));
            pointCoords.push_back(x1);
            pointCoords.push_back(y1);
            pointLabels.push_back(2.0f);
            pointCoords.push_back(std::max(x1 + 1.0f, x2));
            pointCoords.push_back(std::max(y1 + 1.0f, y2));
            pointLabels.push_back(3.0f);
        }
    }
    if (!hasBox) {
        if (pointLabels.empty()) {
            if (errorOut) {
                *errorOut = QStringLiteral("框选区域位于当前工作区之外，请重新框选。");
            }
            return false;
        }
        pointCoords.push_back(0.0f);
        pointCoords.push_back(0.0f);
        pointLabels.push_back(-1.0f);
    }

    const std::int64_t numPoints = static_cast<std::int64_t>(pointLabels.size());
    const std::array<std::int64_t, 4> embShape = {1, 256, 64, 64};
    const std::array<std::int64_t, 3> coordsShape = {1, numPoints, 2};
    const std::array<std::int64_t, 2> labelsShape = {1, numPoints};

    constexpr const char* kInputNames[] = {"image_embeddings", "point_coords", "point_labels"};
    constexpr const char* kOutputNames[] = {"scores", "masks"};

    try {
        std::array<Ort::Value, 3> inputs = {
            Ort::Value::CreateTensor<float>(
                entry->memInfo,
                const_cast<float*>(encoded.embeddings.data()),
                encoded.embeddings.size(),
                embShape.data(),
                embShape.size()),
            Ort::Value::CreateTensor<float>(
                entry->memInfo,
                pointCoords.data(),
                pointCoords.size(),
                coordsShape.data(),
                coordsShape.size()),
            Ort::Value::CreateTensor<float>(
                entry->memInfo,
                pointLabels.data(),
                pointLabels.size(),
                labelsShape.data(),
                labelsShape.size()),
        };

        std::vector<Ort::Value> outputs;
        {
            std::lock_guard<std::mutex> runLock(entry->runMutex);
            outputs = entry->session->Run(
                Ort::RunOptions{nullptr},
                kInputNames,
                inputs.data(),
                inputs.size(),
                kOutputNames,
                2);
        }

        if (outputs.size() < 2 || !outputs[0].IsTensor() || !outputs[1].IsTensor()) {
            if (errorOut) {
                *errorOut = QStringLiteral("AI 抠图解码器输出无效。");
            }
            return false;
        }

        const auto scoresInfo = outputs[0].GetTensorTypeAndShapeInfo();
        const auto masksInfo = outputs[1].GetTensorTypeAndShapeInfo();
        const auto masksShape = masksInfo.GetShape();
        if (masksShape.size() != 4 || masksShape[1] <= 0 || masksShape[2] <= 0 || masksShape[3] <= 0) {
            if (errorOut) {
                *errorOut = QStringLiteral("AI 抠图解码器掩膜维度异常。");
            }
            return false;
        }

        const int numMasks = static_cast<int>(masksShape[1]);
        const int maskH = static_cast<int>(masksShape[2]);
        const int maskW = static_cast<int>(masksShape[3]);
        const float* scoresData = outputs[0].GetTensorData<float>();
        const std::size_t scoreCount = scoresInfo.GetElementCount();
        const float* masksData = outputs[1].GetTensorData<float>();

        int chosen = 0;
        if (maskVariant >= 0 && maskVariant < numMasks) {
            chosen = maskVariant;
        } else if (numMasks >= 4) {
            // 与 SAM 官方 SamPredictor 一致：
            // - 单点无框（存在粒度歧义）：在 multi-mask 候选 [1..3] 中取最高分
            // - 框选或多点联合（目标明确）：优先使用专训单掩膜头 [0]，若 [0] 置信度极低则回退全场最优
            if (!hasBox && prompts.points.size() == 1U) {
                chosen = 1;
                float bestS = (scoreCount > 1U) ? scoresData[1] : -1e9f;
                for (int i = 2; i < numMasks && static_cast<std::size_t>(i) < scoreCount; ++i) {
                    if (scoresData[i] > bestS) {
                        bestS = scoresData[i];
                        chosen = i;
                    }
                }
            } else {
                chosen = 0;
                const float s0 = (scoreCount > 0U) ? scoresData[0] : 0.0f;
                if (s0 < 0.55f) {
                    float bestS = s0;
                    for (int i = 1; i < numMasks && static_cast<std::size_t>(i) < scoreCount; ++i) {
                        if (scoresData[i] > bestS + 0.12f) {
                            bestS = scoresData[i];
                            chosen = i;
                        }
                    }
                }
            }
        } else {
            float bestS = (scoreCount > 0U) ? scoresData[0] : -1e9f;
            for (int i = 1; i < numMasks && static_cast<std::size_t>(i) < scoreCount; ++i) {
                if (scoresData[i] > bestS) {
                    bestS = scoresData[i];
                    chosen = i;
                }
            }
        }

        if (outSelectedVariant) {
            *outSelectedVariant = chosen;
        }
        if (outScore) {
            *outScore = (static_cast<std::size_t>(chosen) < scoreCount) ? scoresData[chosen] : 0.0f;
        }

        // 精确反去补边（Unpad）并双线性映射到工作分辨率（中心对齐零偏移）
        const float* chosenLogits = masksData + static_cast<std::size_t>(chosen) * maskH * maskW;
        cv::Mat rawLogits(maskH, maskW, CV_32FC1, const_cast<float*>(chosenLogits));

        const int workW = encoded.workingSize.width();
        const int workH = encoded.workingSize.height();
        const double validMaskW = static_cast<double>(encoded.resizedW) * (static_cast<double>(maskW) / kSamInputSize);
        const double validMaskH = static_cast<double>(encoded.resizedH) * (static_cast<double>(maskH) / kSamInputSize);
        const double ax = validMaskW / static_cast<double>(workW);
        const double ay = validMaskH / static_cast<double>(workH);
        const double bx = 0.5 * ax - 0.5;
        const double by = 0.5 * ay - 0.5;

        cv::Mat invAff(2, 3, CV_64FC1, cv::Scalar(0.0));
        invAff.at<double>(0, 0) = ax;
        invAff.at<double>(0, 2) = bx;
        invAff.at<double>(1, 1) = ay;
        invAff.at<double>(1, 2) = by;
        cv::Mat workLogits(workH, workW, CV_32FC1);
        cv::warpAffine(
            rawLogits,
            workLogits,
            invAff,
            cv::Size(workW, workH),
            cv::WARP_INVERSE_MAP | cv::INTER_LINEAR,
            cv::BORDER_REPLICATE);

        // 将 logit 平滑映射为 [0..1] 前景概率（保留边界梯度供三通道引导滤波精贴边缘）
        outProb01.resize(static_cast<std::size_t>(workW) * workH);
        constexpr float kSlope = 1.15f;
        for (int y = 0; y < workH; ++y) {
            const float* srcRow = workLogits.ptr<float>(y);
            float* dstRow = outProb01.data() + static_cast<std::size_t>(y) * workW;
            for (int x = 0; x < workW; ++x) {
                const float z = std::clamp(srcRow[x] * kSlope, -14.0f, 14.0f);
                dstRow[x] = 1.0f / (1.0f + std::exp(-z));
            }
        }
        return true;
    } catch (const Ort::Exception& ex) {
        if (errorOut) {
            *errorOut = QStringLiteral("AI 抠图提示解码失败：%1").arg(QString::fromUtf8(ex.what()));
        }
        return false;
    } catch (const std::exception& ex) {
        if (errorOut) {
            *errorOut = QStringLiteral("AI 抠图提示解码失败：%1").arg(QString::fromUtf8(ex.what()));
        }
        return false;
    }
}

} // namespace yh::algo::matting
