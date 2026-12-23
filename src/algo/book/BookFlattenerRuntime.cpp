#include "algo/book/BookFlattenerRuntime.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace yh::algo::flattener {

namespace {

bool parseShapeArray(const QJsonValue& val, std::vector<std::int64_t>& outShape)
{
    if (!val.isArray()) {
        return false;
    }
    const QJsonArray arr = val.toArray();
    if (arr.isEmpty()) {
        return false;
    }
    outShape.clear();
    outShape.reserve(static_cast<std::size_t>(arr.size()));
    for (const QJsonValue& v : arr) {
        const std::int64_t dim = static_cast<std::int64_t>(v.toInteger(-1));
        if (dim <= 0) {
            return false;
        }
        outShape.push_back(dim);
    }
    return true;
}

std::size_t shapeElementCount(const std::vector<std::int64_t>& shape) noexcept
{
    if (shape.empty()) {
        return 0;
    }
    std::size_t total = 1;
    for (std::int64_t d : shape) {
        if (d <= 0) {
            return 0;
        }
        total *= static_cast<std::size_t>(d);
    }
    return total;
}

bool parseFlattenerManifest(const QString& modelDir, FlattenerManifest& out, QString* errorOut)
{
    const QString manifestPath = QDir(modelDir).filePath(QStringLiteral("manifest.json"));
    QFile f(manifestPath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        if (errorOut) {
            *errorOut = QStringLiteral("展平组件未就绪，缺少配置文件。");
        }
        return false;
    }
    QJsonParseError parseErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut) {
            *errorOut = QStringLiteral("展平组件配置解析失败。");
        }
        return false;
    }

    const QJsonObject root = doc.object();
    out.schema = root[QStringLiteral("schema")].toString();
    out.version = root[QStringLiteral("version")].toString();
    const QJsonObject models = root[QStringLiteral("models")].toObject();
    const QJsonObject gateObj = models[QStringLiteral("gate")].toObject();
    const QJsonObject orientObj = models[QStringLiteral("orient")].toObject();
    const QJsonObject dewarpObj = models[QStringLiteral("dewarp")].toObject();

    if (out.schema != QStringLiteral("flattener-web-bundle-1")
        || out.version.isEmpty()
        || dewarpObj[QStringLiteral("grid_convention")].toString() != QStringLiteral("flattener")) {
        if (errorOut) {
            *errorOut = QStringLiteral("展平组件配置格式不兼容。");
        }
        return false;
    }

    const QRegularExpression onnxFileRe(QStringLiteral("^[\\w.-]+\\.onnx$"));
    auto readModelFile = [&](const QJsonObject& obj, QString& dst) -> bool {
        dst = obj[QStringLiteral("file")].toString();
        if (!onnxFileRe.match(dst).hasMatch()) {
            if (errorOut) {
                *errorOut = QStringLiteral("展平组件配置不完整。");
            }
            return false;
        }
        const QString full = QDir(modelDir).filePath(dst);
        if (!QFileInfo::exists(full)) {
            if (errorOut) {
                *errorOut = QStringLiteral("缺少必要的展平组件文件。");
            }
            return false;
        }
        return true;
    };

    if (!readModelFile(gateObj, out.gateFile)
        || !readModelFile(orientObj, out.orientFile)
        || !readModelFile(dewarpObj, out.dewarpFile)) {
        return false;
    }

    const QJsonArray gateInSize = gateObj[QStringLiteral("input_size")].toArray();
    if (gateInSize.size() == 2) {
        out.gateH = gateInSize[0].toInt(192);
        out.gateW = gateInSize[1].toInt(144);
    }
    if (!parseShapeArray(gateObj[QStringLiteral("inputs")].toObject()[QStringLiteral("image")], out.gateInputShape)) {
        out.gateInputShape = {1, 3, out.gateH, out.gateW};
    }

    const QJsonObject orientInputs = orientObj[QStringLiteral("inputs")].toObject();
    const QJsonObject orientCfg = orientObj[QStringLiteral("config")].toObject();
    out.orientConfig.globalSize = orientCfg[QStringLiteral("global_size")].toInt(256);
    out.orientConfig.patchSize = orientCfg[QStringLiteral("patch_size")].toInt(128);
    out.orientConfig.patches = orientCfg[QStringLiteral("patches")].toInt(4);
    out.orientConfig.pageLongSide = orientCfg[QStringLiteral("page_long_side")].toInt(1024);
    out.orientConfig.energyGrid = orientCfg[QStringLiteral("energy_grid")].toInt(8);
    out.orientConfig.padValue = orientCfg[QStringLiteral("pad_value")].toInt(128);
    out.orientThreshold = orientObj[QStringLiteral("threshold")].toDouble(0.9);
    if (!parseShapeArray(orientInputs[QStringLiteral("global_view")], out.orientGlobalShape)) {
        out.orientGlobalShape = {1, 1, out.orientConfig.globalSize, out.orientConfig.globalSize};
    }
    if (!parseShapeArray(orientInputs[QStringLiteral("patches")], out.orientPatchesShape)) {
        out.orientPatchesShape = {
            1,
            out.orientConfig.patches,
            1,
            out.orientConfig.patchSize,
            out.orientConfig.patchSize
        };
    }

    const QJsonArray dewarpInSize = dewarpObj[QStringLiteral("input_size")].toArray();
    if (dewarpInSize.size() == 2) {
        out.dewarpH = dewarpInSize[0].toInt(712);
        out.dewarpW = dewarpInSize[1].toInt(488);
    }
    const QJsonArray dewarpGridSize = dewarpObj[QStringLiteral("grid_size")].toArray();
    if (dewarpGridSize.size() == 2) {
        out.gridRows = dewarpGridSize[0].toInt(45);
        out.gridCols = dewarpGridSize[1].toInt(31);
    }
    out.dewarpTta = dewarpObj[QStringLiteral("tta")].toString(QStringLiteral("flip"));
    if (!parseShapeArray(dewarpObj[QStringLiteral("inputs")].toObject()[QStringLiteral("image")], out.dewarpInputShape)) {
        out.dewarpInputShape = {1, 3, out.dewarpH, out.dewarpW};
    }
    return true;
}

Ort::Env& sharedOrtEnv()
{
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "yunhua_flattener");
    return env;
}

std::unique_ptr<Ort::Session> loadOrtSessionFromFile(
    const QString& modelPath,
    const Ort::SessionOptions& opts,
    QString* errorOut)
{
    QFile file(modelPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorOut) {
            *errorOut = QStringLiteral("无法读取展平组件文件。");
        }
        return nullptr;
    }
    const QByteArray bytes = file.readAll();
    if (bytes.isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("展平组件文件为空或已损坏。");
        }
        return nullptr;
    }
    try {
        // 使用内存缓冲加载，避免 Windows 含中文路径时的窄字符路径编码问题
        return std::make_unique<Ort::Session>(
            sharedOrtEnv(),
            bytes.constData(),
            static_cast<std::size_t>(bytes.size()),
            opts);
    } catch (const Ort::Exception&) {
        if (errorOut) {
            *errorOut = QStringLiteral("展平组件初始化失败。");
        }
        return nullptr;
    } catch (const std::exception&) {
        if (errorOut) {
            *errorOut = QStringLiteral("展平组件初始化失败。");
        }
        return nullptr;
    }
}

struct CachedBundleEntry {
    std::shared_ptr<const FlattenerSessionBundle> bundle;
};

std::mutex g_bundlePoolMutex;
std::unordered_map<std::string, CachedBundleEntry> g_bundlePool;

} // namespace

struct FlattenerSessionBundle::Impl {
    FlattenerManifest manifest;
    Ort::MemoryInfo memInfo{Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault)};

    mutable std::mutex gateMutex;
    std::unique_ptr<Ort::Session> gateSession;

    mutable std::mutex orientMutex;
    std::unique_ptr<Ort::Session> orientSession;

    mutable std::mutex dewarpMutex;
    std::unique_ptr<Ort::Session> dewarpSession;
};

FlattenerSessionBundle::FlattenerSessionBundle(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

FlattenerSessionBundle::~FlattenerSessionBundle() = default;

const FlattenerManifest& FlattenerSessionBundle::manifest() const noexcept
{
    return m_impl->manifest;
}

bool FlattenerSessionBundle::runGate(
    const std::vector<float>& inputChw,
    std::vector<float>& outProb,
    QString* errorOut) const
{
    const auto& mf = m_impl->manifest;
    const std::size_t expectedIn = shapeElementCount(mf.gateInputShape);
    if (inputChw.size() != expectedIn || !m_impl->gateSession) {
        if (errorOut) {
            *errorOut = QStringLiteral("书页区域检测未就绪。");
        }
        return false;
    }

    try {
        std::lock_guard<std::mutex> lock(m_impl->gateMutex);
        Ort::Value inTensor = Ort::Value::CreateTensor<float>(
            m_impl->memInfo,
            const_cast<float*>(inputChw.data()),
            inputChw.size(),
            mf.gateInputShape.data(),
            mf.gateInputShape.size());
        const char* inNames[1] = {"image"};
        const char* outNames[1] = {"probability"};
        auto outs = m_impl->gateSession->Run(
            Ort::RunOptions{nullptr},
            inNames,
            &inTensor,
            1,
            outNames,
            1);
        if (outs.empty() || !outs[0].IsTensor()) {
            if (errorOut) {
                *errorOut = QStringLiteral("书页区域检测结果异常。");
            }
            return false;
        }
        const auto info = outs[0].GetTensorTypeAndShapeInfo();
        const std::size_t count = info.GetElementCount();
        const std::size_t expectedOut = static_cast<std::size_t>(mf.gateH) * static_cast<std::size_t>(mf.gateW);
        if (count != expectedOut) {
            if (errorOut) {
                *errorOut = QStringLiteral("书页区域检测结果异常。");
            }
            return false;
        }
        const float* ptr = outs[0].GetTensorData<float>();
        outProb.assign(ptr, ptr + count);
        for (float v : outProb) {
            if (!std::isfinite(v)) {
                if (errorOut) {
                    *errorOut = QStringLiteral("书页区域检测结果异常。");
                }
                return false;
            }
        }
        return true;
    } catch (const std::exception&) {
        if (errorOut) {
            *errorOut = QStringLiteral("书页区域检测失败，请重试。");
        }
        return false;
    }
}

bool FlattenerSessionBundle::runOrient(
    const std::vector<float>& globalView,
    const std::vector<float>& patches,
    std::array<float, 4>& outProbs,
    QString* errorOut) const
{
    const auto& mf = m_impl->manifest;
    if (globalView.size() != shapeElementCount(mf.orientGlobalShape)
        || patches.size() != shapeElementCount(mf.orientPatchesShape)
        || !m_impl->orientSession) {
        if (errorOut) {
            *errorOut = QStringLiteral("页面朝向识别未就绪。");
        }
        return false;
    }

    try {
        std::lock_guard<std::mutex> lock(m_impl->orientMutex);
        std::array<Ort::Value, 2> inTensors = {
            Ort::Value::CreateTensor<float>(
                m_impl->memInfo,
                const_cast<float*>(globalView.data()),
                globalView.size(),
                mf.orientGlobalShape.data(),
                mf.orientGlobalShape.size()),
            Ort::Value::CreateTensor<float>(
                m_impl->memInfo,
                const_cast<float*>(patches.data()),
                patches.size(),
                mf.orientPatchesShape.data(),
                mf.orientPatchesShape.size())
        };
        const char* inNames[2] = {"global_view", "patches"};
        const char* outNames[1] = {"probabilities"};
        auto outs = m_impl->orientSession->Run(
            Ort::RunOptions{nullptr},
            inNames,
            inTensors.data(),
            2,
            outNames,
            1);
        if (outs.empty() || !outs[0].IsTensor()) {
            if (errorOut) {
                *errorOut = QStringLiteral("页面朝向识别结果异常。");
            }
            return false;
        }
        const auto info = outs[0].GetTensorTypeAndShapeInfo();
        if (info.GetElementCount() < 4U) {
            if (errorOut) {
                *errorOut = QStringLiteral("页面朝向识别结果异常。");
            }
            return false;
        }
        const float* ptr = outs[0].GetTensorData<float>();
        for (int i = 0; i < 4; ++i) {
            if (!std::isfinite(ptr[i])) {
                if (errorOut) {
                    *errorOut = QStringLiteral("页面朝向识别结果异常。");
                }
                return false;
            }
            outProbs[static_cast<std::size_t>(i)] = ptr[i];
        }
        return true;
    } catch (const std::exception&) {
        if (errorOut) {
            *errorOut = QStringLiteral("页面朝向识别失败，请重试。");
        }
        return false;
    }
}

bool FlattenerSessionBundle::runDewarp(
    const std::vector<float>& inputChw,
    std::vector<float>& outGridChw,
    QString* errorOut) const
{
    const auto& mf = m_impl->manifest;
    const std::size_t expectedIn = shapeElementCount(mf.dewarpInputShape);
    if (inputChw.size() != expectedIn || !m_impl->dewarpSession) {
        if (errorOut) {
            *errorOut = QStringLiteral("书页曲面展平未就绪。");
        }
        return false;
    }

    try {
        std::lock_guard<std::mutex> lock(m_impl->dewarpMutex);
        Ort::Value inTensor = Ort::Value::CreateTensor<float>(
            m_impl->memInfo,
            const_cast<float*>(inputChw.data()),
            inputChw.size(),
            mf.dewarpInputShape.data(),
            mf.dewarpInputShape.size());
        const char* inNames[1] = {"image"};
        const char* outNames[1] = {"grid"};
        auto outs = m_impl->dewarpSession->Run(
            Ort::RunOptions{nullptr},
            inNames,
            &inTensor,
            1,
            outNames,
            1);
        if (outs.empty() || !outs[0].IsTensor()) {
            if (errorOut) {
                *errorOut = QStringLiteral("书页曲面展平结果异常。");
            }
            return false;
        }
        const auto info = outs[0].GetTensorTypeAndShapeInfo();
        const std::size_t count = info.GetElementCount();
        const std::size_t expectedOut = 2U * static_cast<std::size_t>(mf.gridRows) * static_cast<std::size_t>(mf.gridCols);
        if (count != expectedOut) {
            if (errorOut) {
                *errorOut = QStringLiteral("书页曲面展平结果异常。");
            }
            return false;
        }
        const float* ptr = outs[0].GetTensorData<float>();
        outGridChw.assign(ptr, ptr + count);
        return true;
    } catch (const std::exception&) {
        if (errorOut) {
            *errorOut = QStringLiteral("书页曲面展平失败，请重试。");
        }
        return false;
    }
}

std::shared_ptr<const FlattenerSessionBundle> acquireFlattenerBundle(
    const QString& modelDir,
    QString* errorOut)
{
    if (modelDir.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QStringLiteral("展平组件未就绪，请检查程序安装文件。");
        }
        return nullptr;
    }

    const QString canon = QFileInfo(modelDir).canonicalFilePath();
    const QString dirKey = canon.isEmpty() ? QDir::cleanPath(modelDir) : canon;
    const std::string key = dirKey.toStdString();

    {
        std::lock_guard<std::mutex> lock(g_bundlePoolMutex);
        auto it = g_bundlePool.find(key);
        if (it != g_bundlePool.end() && it->second.bundle) {
            return it->second.bundle;
        }
    }

    auto impl = std::make_unique<FlattenerSessionBundle::Impl>();
    if (!parseFlattenerManifest(dirKey, impl->manifest, errorOut)) {
        return nullptr;
    }

    Ort::SessionOptions opts;
    opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    const unsigned int hw = std::max(1U, std::thread::hardware_concurrency());
    opts.SetIntraOpNumThreads(static_cast<int>(std::min(8U, hw)));
    opts.SetInterOpNumThreads(1);

    impl->gateSession = loadOrtSessionFromFile(QDir(dirKey).filePath(impl->manifest.gateFile), opts, errorOut);
    if (!impl->gateSession) {
        return nullptr;
    }
    impl->orientSession = loadOrtSessionFromFile(QDir(dirKey).filePath(impl->manifest.orientFile), opts, errorOut);
    if (!impl->orientSession) {
        return nullptr;
    }
    impl->dewarpSession = loadOrtSessionFromFile(QDir(dirKey).filePath(impl->manifest.dewarpFile), opts, errorOut);
    if (!impl->dewarpSession) {
        return nullptr;
    }

    std::shared_ptr<const FlattenerSessionBundle> created(new FlattenerSessionBundle(std::move(impl)));
    std::lock_guard<std::mutex> lock(g_bundlePoolMutex);
    auto& slot = g_bundlePool[key];
    if (!slot.bundle) {
        slot.bundle = created;
    }
    return slot.bundle;
}

} // namespace yh::algo::flattener
