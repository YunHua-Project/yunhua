#pragma once

#include "algo/book/BookFlattenerMath.h"

#include <QString>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace yh::algo::flattener {

struct FlattenerManifest {
    QString schema;
    QString version;

    QString gateFile;
    int gateH = 192;
    int gateW = 144;
    std::vector<std::int64_t> gateInputShape;
    QString gateOutputName = QStringLiteral("probability");

    QString orientFile;
    std::vector<std::int64_t> orientGlobalShape;
    std::vector<std::int64_t> orientPatchesShape;
    FlattenerOrientConfig orientConfig;
    double orientThreshold = 0.9;

    QString dewarpFile;
    int dewarpH = 712;
    int dewarpW = 488;
    int gridRows = 45;
    int gridCols = 31;
    std::vector<std::int64_t> dewarpInputShape;
    QString dewarpOutputName = QStringLiteral("grid");
    QString dewarpTta = QStringLiteral("flip");
};

// 线程安全的 devworld/flattener ONNX Runtime 会话包（按模型目录缓存复用）
class FlattenerSessionBundle {
public:
    ~FlattenerSessionBundle();

    const FlattenerManifest& manifest() const noexcept;

    bool runGate(
        const std::vector<float>& inputChw,
        std::vector<float>& outProb,
        QString* errorOut = nullptr) const;

    bool runOrient(
        const std::vector<float>& globalView,
        const std::vector<float>& patches,
        std::array<float, 4>& outProbs,
        QString* errorOut = nullptr) const;

    bool runDewarp(
        const std::vector<float>& inputChw,
        std::vector<float>& outGridChw,
        QString* errorOut = nullptr) const;

private:
    struct Impl;
    explicit FlattenerSessionBundle(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;

    friend std::shared_ptr<const FlattenerSessionBundle> acquireFlattenerBundle(
        const QString& modelDir,
        QString* errorOut);
};

// 解析 manifest.json 并加载/缓存 gate.onnx、orient.onnx、dewarp.onnx 三个 ONNX Runtime 会话
std::shared_ptr<const FlattenerSessionBundle> acquireFlattenerBundle(
    const QString& modelDir,
    QString* errorOut = nullptr);

} // namespace yh::algo::flattener
