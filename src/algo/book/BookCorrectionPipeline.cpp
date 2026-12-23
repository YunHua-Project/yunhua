#include "algo/book/BookCorrectionPipeline.h"

#include "algo/book/BookFlattenerMath.h"
#include "algo/book/BookFlattenerRuntime.h"
#include "algo/book/BookOnnxRuntime.h"
#include "core/Tile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace yh::algo {

namespace {

using namespace flattener;

inline bool isCancelled(const std::atomic<bool>* cancelFlag) noexcept
{
    return cancelFlag && cancelFlag->load(std::memory_order_acquire);
}

// 从稀疏分块 PaintDevice（Rgba8Premul）读取为不透明白底合成的 RGBA8 直线像素缓冲（与 sharp.flatten(#ffffff) 对齐）
FlattenerPixels readDeviceFlattenedWhiteRgba8(const core::PaintDevice& device, const QSize& size)
{
    FlattenerPixels out;
    out.width = size.width();
    out.height = size.height();
    const std::size_t pxCount = static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height);
    out.data.resize(pxCount * 4U);
    device.readRect(QRect(QPoint(0, 0), size), out.data.data(), out.width * 4);

    for (std::size_t i = 0; i < pxCount; ++i) {
        std::uint8_t* p = out.data.data() + i * 4U;
        const int a = static_cast<int>(p[3]);
        if (a == 255) {
            continue;
        }
        if (a == 0) {
            p[0] = 255;
            p[1] = 255;
            p[2] = 255;
            p[3] = 255;
        } else {
            const int invA = 255 - a;
            p[0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(p[0]) + (255 * invA + 127) / 255, 0, 255));
            p[1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(p[1]) + (255 * invA + 127) / 255, 0, 255));
            p[2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(p[2]) + (255 * invA + 127) / 255, 0, 255));
            p[3] = 255;
        }
    }
    return out;
}

std::shared_ptr<core::PaintDevice> writeFlattenerPixelsToDevice(const FlattenerPixels& pixels)
{
    auto dev = std::make_shared<core::PaintDevice>(core::PixelFormat::Rgba8Premul);
    if (pixels.width <= 0 || pixels.height <= 0 || pixels.data.empty()) {
        return dev;
    }
    const int w = pixels.width;
    const int h = pixels.height;
    const int tilesX = (w + core::kTileSize - 1) / core::kTileSize;
    const int tilesY = (h + core::kTileSize - 1) / core::kTileSize;
    dev->reserveTiles(static_cast<std::size_t>(tilesX) * static_cast<std::size_t>(tilesY));

    constexpr int kBandH = 256;
    for (int y0 = 0; y0 < h; y0 += kBandH) {
        const int curH = std::min(kBandH, h - y0);
        const std::uint8_t* srcPtr = pixels.data.data()
            + static_cast<std::size_t>(y0) * static_cast<std::size_t>(w) * 4U;
        dev->writeRect(QRect(0, y0, w, curH), srcPtr, w * 4);
    }
    return dev;
}

struct OrientOutput {
    bool ok = false;
    int k = 0;
    bool accepted = false;
    QString error;
};

struct FlattenPassOutcome {
    bool ok = false;
    bool cancelled = false;
    BookCorrectionStatus errorStatus = BookCorrectionStatus::InvalidGrid;
    QString error;
    FlattenerGrid grid;
    QStringList notes;
    CornerFillRestore restore;
};

} // namespace

BookCorrectionResult runAutoBookCorrection(
    const core::PaintDevice& srcDevice,
    const QSize& srcSize,
    const BookCorrectionOptions& options,
    const BookProgressFn& progressFn,
    const std::atomic<bool>* cancelFlag)
{
    BookCorrectionResult result;
    auto report = [&](const QString& stage, double frac) {
        if (progressFn) {
            progressFn(stage, std::clamp(frac, 0.0, 1.0));
        }
    };

    if (!srcSize.isValid() || srcSize.width() < 2 || srcSize.height() < 2) {
        result.status = BookCorrectionStatus::TooSmall;
        result.summary = QStringLiteral("图像尺寸过小，无法执行展平修正。");
        return result;
    }
    if (isCancelled(cancelFlag)) {
        result.status = BookCorrectionStatus::Cancelled;
        result.summary = QStringLiteral("已取消页面修正。");
        return result;
    }

    report(QStringLiteral("正在初始化展平引擎..."), 0.06);
    const QString modelDir = options.flattenerModelDir.isEmpty()
        ? book_algo::resolveDefaultFlattenerModelDir()
        : options.flattenerModelDir;
    QString loadErr;
    auto bundle = acquireFlattenerBundle(modelDir, &loadErr);
    if (!bundle) {
        result.status = BookCorrectionStatus::ModelUnavailable;
        result.summary = loadErr.isEmpty()
            ? QStringLiteral("展平组件未就绪，请检查程序安装文件。")
            : loadErr;
        return result;
    }
    const auto& mf = bundle->manifest();

    report(QStringLiteral("正在读取书页像素..."), 0.12);
    FlattenerPixels image = readDeviceFlattenedWhiteRgba8(srcDevice, srcSize);
    if (isCancelled(cancelFlag)) {
        result.status = BookCorrectionStatus::Cancelled;
        result.summary = QStringLiteral("已取消页面修正。");
        return result;
    }

    // 1. 定位书页区域
    report(QStringLiteral("正在检测书页区域..."), 0.16);
    const std::vector<float> gateIn = buildGateInput(image, mf.gateH, mf.gateW);
    std::vector<float> probability;
    QString inferErr;
    if (!bundle->runGate(gateIn, probability, &inferErr)) {
        result.status = BookCorrectionStatus::Failed;
        result.summary = inferErr.isEmpty()
            ? QStringLiteral("书页区域检测失败，请重试。")
            : inferErr;
        return result;
    }
    if (isCancelled(cancelFlag)) {
        result.status = BookCorrectionStatus::Cancelled;
        result.summary = QStringLiteral("已取消页面修正。");
        return result;
    }

    const bool refined = (options.quality == BookCorrectionQuality::Refined);
    const bool useFlipTta = refined && (mf.dewarpTta == QStringLiteral("flip"));

    auto predict = [&](const FlattenerPlacement& view, FlattenerGrid& outGrid, QString& err) -> bool {
        const std::vector<float> input = buildModelInput(image, view, mf.dewarpH, mf.dewarpW);
        std::vector<float> rawGrid;
        if (!bundle->runDewarp(input, rawGrid, &err)) {
            return false;
        }
        FlattenerGrid grid = gridFromCHW(rawGrid.data(), mf.gridRows, mf.gridCols);
        if (useFlipTta) {
            if (isCancelled(cancelFlag)) {
                return false;
            }
            const std::vector<float> mirrored = buildMirroredInput(input, mf.dewarpH, mf.dewarpW);
            std::vector<float> rawMirror;
            if (!bundle->runDewarp(mirrored, rawMirror, &err)) {
                return false;
            }
            grid = blendFlipGrid(grid, gridFromCHW(rawMirror.data(), mf.gridRows, mf.gridCols));
        }
        outGrid = composeGrid(grid, view);
        return true;
    };

    auto box = findPageBox(probability.data(), mf.gateH, mf.gateW, image.width, image.height);
    const auto components = findPageComponents(probability.data(), mf.gateH, mf.gateW);
    if (isGateSplit(components)) {
        report(QStringLiteral("正在定位书页边界..."), 0.24);
        FlattenerGrid whole0;
        QString wholeErr;
        if (!predict(wholePlacement(image.width, image.height), whole0, wholeErr)) {
            if (isCancelled(cancelFlag)) {
                result.status = BookCorrectionStatus::Cancelled;
                result.summary = QStringLiteral("已取消页面修正。");
                return result;
            }
            result.status = BookCorrectionStatus::Failed;
            result.summary = wholeErr;
            return result;
        }
        if (validateGrid(whole0).isEmpty()) {
            const auto outlineBox = findSplitPageBox(
                whole0, components, mf.gateH, mf.gateW, image.width, image.height);
            if (outlineBox.has_value()) {
                box = outlineBox;
            }
        }
    }

    if (!box.has_value()) {
        result.status = BookCorrectionStatus::NoPage;
        result.summary = QStringLiteral("未能识别到清晰的书页区域，已保留当前图像。");
        return result;
    }

    const FlattenerPlacement boxView = boxPlacement(*box, image.width, image.height);
    FlattenerPlacement placement = boxView;
    int rotation = 0;

    auto runOrient = [&](const FlattenerPixels& px, const FlattenerPlacement& view) -> OrientOutput {
        OrientOutput out;
        const FlattenerOrientViews views = buildOrientationViews(px, view, mf.orientConfig);
        std::array<float, 4> probs{};
        if (!bundle->runOrient(views.globalView, views.patches, probs, &out.error)) {
            out.ok = false;
            return out;
        }
        int bestK = 0;
        for (int i = 1; i < 4; ++i) {
            if (probs[static_cast<std::size_t>(i)] > probs[static_cast<std::size_t>(bestK)]) {
                bestK = i;
            }
        }
        out.ok = true;
        out.k = bestK;
        out.accepted = (static_cast<double>(probs[static_cast<std::size_t>(bestK)]) >= mf.orientThreshold);
        return out;
    };

    // 2. Pre-Orient：展平前朝向判别
    if (options.autoOrient) {
        if (isCancelled(cancelFlag)) {
            result.status = BookCorrectionStatus::Cancelled;
            result.summary = QStringLiteral("已取消页面修正。");
            return result;
        }
        report(QStringLiteral("正在识别书页朝向..."), 0.32);
        const OrientOutput ori = runOrient(image, placement);
        if (!ori.ok) {
            result.status = BookCorrectionStatus::Failed;
            result.summary = ori.error.isEmpty()
                ? QStringLiteral("书页朝向识别失败，请重试。")
                : ori.error;
            return result;
        }
        if (ori.accepted) {
            rotation = ori.k;
            placement = turnPlacement(placement, ori.k);
        }
    }

    int passes = 0;

    auto flatten = [&](const FlattenerPlacement& initialPlacement,
                       int quarter,
                       double baseFraction,
                       double spanFraction) -> FlattenPassOutcome {
        FlattenPassOutcome out;
        FlattenerPlacement currentPlacement = initialPlacement;

        if (isCancelled(cancelFlag)) {
            out.cancelled = true;
            return out;
        }
        report(QStringLiteral("正在展平书页曲面..."), baseFraction);
        FlattenerGrid grid;
        QString err;
        if (!predict(currentPlacement, grid, err)) {
            out.cancelled = isCancelled(cancelFlag);
            out.errorStatus = BookCorrectionStatus::Failed;
            out.error = err;
            return out;
        }
        ++passes;

        const QString firstErr = validateGrid(grid);
        if (!firstErr.isEmpty()) {
            out.errorStatus = BookCorrectionStatus::InvalidGrid;
            out.error = firstErr;
            return out;
        }

        const auto dist0 = computeGridDistortion(grid, image.width, image.height);
        const double bend = dist0.has_value() ? dist0->bend : 0.0;
        const auto gaps = (bend >= 0.02)
            ? detectCornerGaps(probability.data(), mf.gateW, mf.gateH, image.width, image.height)
            : std::vector<std::vector<Point2D>>{};
        if (!gaps.empty()) {
            if (isCancelled(cancelFlag)) {
                out.cancelled = true;
                return out;
            }
            report(QStringLiteral("正在补全缺失页角并重新展平..."), baseFraction + spanFraction * 0.25);
            CornerFillRestore unpaint = fillCornerGaps(image, gaps, probability.data(), mf.gateW, mf.gateH);
            FlattenerGrid filled;
            if (!predict(currentPlacement, filled, err)) {
                unpaint.restore(image);
                out.cancelled = isCancelled(cancelFlag);
                out.errorStatus = BookCorrectionStatus::Failed;
                out.error = err;
                return out;
            }
            ++passes;

            const bool filledValid = validateGrid(filled).isEmpty();
            double afterBend = std::numeric_limits<double>::infinity();
            if (filledValid) {
                const auto distFilled = computeGridDistortion(filled, image.width, image.height);
                if (distFilled.has_value()) {
                    afterBend = distFilled->bend;
                }
            }
            if (afterBend < 0.8 * bend) {
                grid = std::move(filled);
                out.restore = std::move(unpaint);
            } else {
                unpaint.restore(image);
            }
        }

        if (refined) {
            for (int i = 0; i < 2; ++i) {
                if (isCancelled(cancelFlag)) {
                    out.restore.restore(image);
                    out.cancelled = true;
                    return out;
                }
                report(
                    QStringLiteral("正在精细修正书页边缘（%1/2）...").arg(i + 1),
                    baseFraction + spanFraction * (0.45 + 0.25 * static_cast<double>(i)));
                const auto estAngle = estimatePageAngleDeg(grid, image.width, image.height);
                const double angleDeg = estAngle.value_or(static_cast<double>(quarter) * 90.0);
                currentPlacement = buildTightPlacement(grid, image.width, image.height, angleDeg);
                FlattenerGrid next;
                if (!predict(currentPlacement, next, err)) {
                    out.restore.restore(image);
                    out.cancelled = isCancelled(cancelFlag);
                    out.errorStatus = BookCorrectionStatus::Failed;
                    out.error = err;
                    return out;
                }
                ++passes;

                if (!validateGrid(next).isEmpty()) {
                    out.notes.append(QStringLiteral("边缘精细化阶段出现不稳定，已保留上一步有效展平结果。"));
                    break;
                }
                grid = std::move(next);
            }
        }

        out.ok = true;
        out.grid = std::move(grid);
        return out;
    };

    // 3. Dewarp 主展平
    FlattenPassOutcome flat = flatten(placement, rotation, 0.40, 0.36);
    if (flat.cancelled) {
        result.status = BookCorrectionStatus::Cancelled;
        result.summary = QStringLiteral("已取消页面修正。");
        return result;
    }
    if (!flat.ok) {
        result.status = flat.errorStatus;
        result.summary = flat.error.isEmpty()
            ? QStringLiteral("书页曲面展平失败，请确保书页四边完整可见。")
            : flat.error;
        return result;
    }

    FlattenerGrid grid = std::move(flat.grid);
    QStringList notes = std::move(flat.notes);
    bool uncertain = false;

    // 4. Post-Orient：展平预览复核文字朝向
    if (options.autoOrient) {
        if (isCancelled(cancelFlag)) {
            result.status = BookCorrectionStatus::Cancelled;
            result.summary = QStringLiteral("已取消页面修正。");
            return result;
        }
        report(QStringLiteral("正在复核页面朝向..."), 0.78);
        auto checkOrient = [&](const FlattenerGrid& candidateGrid, bool& tooSmall) -> OrientOutput {
            tooSmall = false;
            int ph = 0;
            int pw = 0;
            if (!computeOutputSize(candidateGrid, image.width, image.height, 1024, 4000000, ph, pw)) {
                tooSmall = true;
                return {};
            }
            const FlattenerPixels preview = renderFlattenedImage(image, candidateGrid, ph, pw);
            return runOrient(preview, wholePlacement(pw, ph));
        };

        bool previewTooSmall = false;
        const OrientOutput postOri = checkOrient(grid, previewTooSmall);
        if (previewTooSmall) {
            result.status = BookCorrectionStatus::TooSmall;
            result.summary = QStringLiteral("检测到的书页区域过小或过窄，已保留当前图像。");
            return result;
        }
        if (!postOri.ok) {
            result.status = BookCorrectionStatus::Failed;
            result.summary = postOri.error.isEmpty()
                ? QStringLiteral("展平后朝向复核失败。")
                : postOri.error;
            return result;
        }

        uncertain = !postOri.accepted;
        if (postOri.accepted) {
            grid = quarterTurnGrid(grid, postOri.k);
            rotation = (rotation + postOri.k) % 4;
        } else if (postOri.k != 0) {
            report(QStringLiteral("正在按建议朝向二次展平确认..."), 0.82);
            const int quarter = (rotation + postOri.k) % 4;
            const FlattenerPlacement view = turnPlacement(boxView, quarter);
            FlattenPassOutcome again = flatten(view, quarter, 0.83, 0.05);
            if (again.cancelled) {
                result.status = BookCorrectionStatus::Cancelled;
                result.summary = QStringLiteral("已取消页面修正。");
                return result;
            }
            if (again.ok) {
                bool againTooSmall = false;
                const OrientOutput confirmed = checkOrient(again.grid, againTooSmall);
                if (!againTooSmall && confirmed.ok && confirmed.accepted && confirmed.k == 0) {
                    grid = std::move(again.grid);
                    notes = std::move(again.notes);
                    rotation = quarter;
                    uncertain = false;
                } else {
                    again.restore.restore(image);
                }
            }
        }
    }

    QStringList warnings = notes;
    if (uncertain) {
        warnings.append(QStringLiteral("文字朝向置信度不足，请人工核对结果方向。"));
    }
    const auto finalDist = computeGridDistortion(grid, image.width, image.height);
    if (finalDist.has_value() && finalDist->bend >= 0.05) {
        warnings.append(QStringLiteral("书页边角可能仍有轻微弯曲，请核对展平效果。"));
    }

    if (isCancelled(cancelFlag)) {
        result.status = BookCorrectionStatus::Cancelled;
        result.summary = QStringLiteral("已取消页面修正。");
        return result;
    }

    // 5. 全分辨率单次原图重采样渲染 + 密度自适应锐化
    report(QStringLiteral("正在生成展平结果..."), 0.90);
    int outH = 0;
    int outW = 0;
    const int maxSide = std::max(64, options.maxSide);
    const int maxPixels = std::max(4096, options.maxPixels);
    if (!computeOutputSize(grid, image.width, image.height, maxSide, maxPixels, outH, outW)) {
        result.status = BookCorrectionStatus::TooSmall;
        result.summary = QStringLiteral("检测到的书页区域过小或过窄，已保留当前图像。");
        return result;
    }

    FlattenerPixels outputPixels = renderFlattenedImage(image, grid, outH, outW);

    double sharpen = 0.0;
    if (options.autoSharpen) {
        const auto poly = gridOutlinePolygon(grid, image.width, image.height);
        double signedArea2 = 0.0;
        for (std::size_t i = 0, j = poly.size() - 1U; i < poly.size(); j = i++) {
            signedArea2 += (poly[j].x + poly[i].x) * (poly[j].y - poly[i].y);
        }
        const double density = std::sqrt(
            (std::abs(signedArea2) * 0.5)
            / (static_cast<double>(outW) * static_cast<double>(outH)));
        sharpen = computeSharpenAmount(density);
        if (sharpen > 0.0) {
            report(QStringLiteral("正在执行自适应锐化..."), 0.95);
            outputPixels = sharpenFlattenedImage(outputPixels, sharpen);
        }
    }

    const int rotationCW = ((4 - (rotation % 4)) % 4) * 90;

    result.status = BookCorrectionStatus::Flattened;
    result.hasOutput = true;
    result.outputDevice = writeFlattenerPixelsToDevice(outputPixels);
    result.outputSize = QSize(outW, outH);
    result.rotationCW = rotationCW;
    result.passes = passes;
    result.sharpenAmount = sharpen;
    result.warnings = warnings;

    QString summary = QStringLiteral("展平完成（%1")
                          .arg(refined ? QStringLiteral("精细模式") : QStringLiteral("快速模式"));
    if (rotationCW != 0) {
        summary += QStringLiteral("，自动旋正 %1°").arg(rotationCW);
    }
    if (sharpen > 0.0) {
        summary += QStringLiteral("，锐化 %1%").arg(std::lround(sharpen * 100.0));
    }
    summary += QStringLiteral("）");
    if (!warnings.isEmpty()) {
        summary += QStringLiteral("\n提示：") + warnings.join(QStringLiteral("；"));
    }
    result.summary = summary;
    report(QStringLiteral("展平修正完成"), 1.0);
    return result;
}

} // namespace yh::algo
