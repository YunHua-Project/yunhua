#include "algo/book/BookTextLayoutOps.h"

#include "algo/book/BookOnnxRuntime.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace yh::algo {

namespace {

constexpr double kPi = 3.14159265358979323846;

inline double clampD(double v, double lo, double hi) noexcept
{
    return std::max(lo, std::min(hi, v));
}

inline int clampI(int v, int lo, int hi) noexcept
{
    return std::max(lo, std::min(hi, v));
}

double quantileOf(std::vector<double> vals, double q, double fallback)
{
    if (vals.empty()) {
        return fallback;
    }
    const std::size_t idx = static_cast<std::size_t>(
        clampI(static_cast<int>(std::floor(static_cast<double>(vals.size()) * q)),
               0,
               static_cast<int>(vals.size()) - 1));
    std::nth_element(vals.begin(), vals.begin() + static_cast<std::ptrdiff_t>(idx), vals.end());
    return vals[idx];
}

// ============================================================================
// Part A: PP-OCRv5 ONNX 文本排布检测（移植自 xuandu onnxTextDetector.ts）
// ============================================================================

struct RawBox {
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    double score = 0.0;
};

struct LineCluster {
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    double areaSum = 0.0;
    double cxWeighted = 0.0;
    double cyWeighted = 0.0;
    int count = 0;
};

std::vector<RawBox> removeContainedBoxes(const std::vector<RawBox>& boxes)
{
    std::vector<RawBox> sorted = boxes;
    std::sort(sorted.begin(), sorted.end(), [](const RawBox& a, const RawBox& b) {
        return (b.x1 - b.x0) * (b.y1 - b.y0) < (a.x1 - a.x0) * (a.y1 - a.y0);
    });
    std::vector<RawBox> kept;
    kept.reserve(sorted.size());
    for (const auto& b : sorted) {
        const double bArea = std::max(1.0, (b.x1 - b.x0) * (b.y1 - b.y0));
        bool contained = false;
        for (const auto& k : kept) {
            const double ox = std::max(0.0, std::min(b.x1, k.x1) - std::max(b.x0, k.x0));
            const double oy = std::max(0.0, std::min(b.y1, k.y1) - std::max(b.y0, k.y0));
            if (ox * oy >= bArea * 0.78) {
                contained = true;
                break;
            }
        }
        if (!contained) {
            kept.push_back(b);
        }
    }
    return kept;
}

std::vector<RawBox> isolateMainTextCluster(const std::vector<RawBox>& boxes, int width, int height)
{
    if (boxes.size() < 6) {
        return boxes;
    }
    const double padX = static_cast<double>(width) * 0.1;
    const double padY = static_cast<double>(height) * 0.1;
    const std::size_t n = boxes.size();
    std::vector<std::size_t> parent(n);
    for (std::size_t i = 0; i < n; ++i) parent[i] = i;
    const auto find = [&parent](std::size_t i) {
        while (parent[i] != i) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    };

    for (std::size_t i = 0; i < n; ++i) {
        const auto& a = boxes[i];
        for (std::size_t j = i + 1; j < n; ++j) {
            const auto& b = boxes[j];
            const double gx = std::max({0.0, b.x0 - a.x1, a.x0 - b.x1});
            const double gy = std::max({0.0, b.y0 - a.y1, a.y0 - b.y1});
            if (gx <= padX && gy <= padY) {
                const std::size_t ri = find(i);
                const std::size_t rj = find(j);
                if (ri != rj) parent[rj] = ri;
            }
        }
    }

    struct Group {
        std::vector<RawBox> items;
        double area = 0.0;
    };
    std::unordered_map<std::size_t, Group> groups;
    double totalArea = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t r = find(i);
        const auto& b = boxes[i];
        const double area = std::max(1.0, (b.x1 - b.x0) * (b.y1 - b.y0));
        totalArea += area;
        auto& g = groups[r];
        g.items.push_back(b);
        g.area += area;
    }

    std::vector<Group> sorted;
    sorted.reserve(groups.size());
    for (auto& kv : groups) {
        sorted.push_back(std::move(kv.second));
    }
    std::sort(sorted.begin(), sorted.end(), [](const Group& a, const Group& b) {
        return a.area > b.area;
    });
    if (sorted.size() <= 1 || sorted[0].area < totalArea * 0.6) {
        return boxes;
    }

    std::vector<RawBox> kept = sorted[0].items;
    for (std::size_t i = 1; i < sorted.size(); ++i) {
        if (sorted[i].area >= sorted[0].area * 0.14) {
            kept.insert(kept.end(), sorted[i].items.begin(), sorted[i].items.end());
        }
    }
    return kept;
}

std::pair<BookTextDirection, double> inferDirectionFromDetections(const std::vector<RawBox>& boxes)
{
    if (boxes.empty()) {
        return {BookTextDirection::Unknown, 0.0};
    }

    double hArea = 0.0;
    double vArea = 0.0;
    double totalArea = 0.0;
    for (const auto& b : boxes) {
        const double w = b.x1 - b.x0;
        const double h = b.y1 - b.y0;
        const double area = std::max(1.0, w * h);
        totalArea += area;
        if (w > h * 1.25) hArea += area;
        else if (h > w * 1.25) vArea += area;
    }

    const double elongatedSum = hArea + vArea;
    const double aspectScore = (elongatedSum > 0.0) ? (hArea - vArea) / elongatedSum : 0.0;
    if (elongatedSum >= totalArea * 0.3 && std::abs(aspectScore) >= 0.2) {
        return {
            aspectScore >= 0.0 ? BookTextDirection::Horizontal : BookTextDirection::Vertical,
            clampD(std::abs(aspectScore), 0.0, 1.0)
        };
    }

    if (boxes.size() >= 2) {
        int hVotes = 0;
        int vVotes = 0;
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            const auto& a = boxes[i];
            const double aw = a.x1 - a.x0;
            const double ah = a.y1 - a.y0;
            const double acx = (a.x0 + a.x1) * 0.5;
            const double acy = (a.y0 + a.y1) * 0.5;
            double bestH = std::numeric_limits<double>::infinity();
            double bestV = std::numeric_limits<double>::infinity();
            for (std::size_t j = 0; j < boxes.size(); ++j) {
                if (i == j) continue;
                const auto& b = boxes[j];
                const double bw = b.x1 - b.x0;
                const double bh = b.y1 - b.y0;
                const double vOv = std::min(a.y1, b.y1) - std::max(a.y0, b.y0);
                const double hOv = std::min(a.x1, b.x1) - std::max(a.x0, b.x0);
                if (vOv >= std::min(ah, bh) * 0.35) {
                    const double d = std::abs(acx - (b.x0 + b.x1) * 0.5);
                    if (d < bestH) bestH = d;
                }
                if (hOv >= std::min(aw, bw) * 0.35) {
                    const double d = std::abs(acy - (b.y0 + b.y1) * 0.5);
                    if (d < bestV) bestV = d;
                }
            }
            if (bestH < bestV * 0.9) ++hVotes;
            else if (bestV < bestH * 0.9) ++vVotes;
        }
        const int nnTotal = hVotes + vVotes;
        const double nnScore = (nnTotal > 0) ? static_cast<double>(hVotes - vVotes) / static_cast<double>(nnTotal) : 0.0;
        const double combined = (elongatedSum > 0.0) ? (aspectScore * 0.55 + nnScore * 0.45) : nnScore;
        return {
            combined >= 0.0 ? BookTextDirection::Horizontal : BookTextDirection::Vertical,
            clampD(std::abs(combined), 0.0, 1.0)
        };
    }

    const auto& only = boxes[0];
    return {
        (only.x1 - only.x0 >= only.y1 - only.y0) ? BookTextDirection::Horizontal : BookTextDirection::Vertical,
        0.5
    };
}

std::vector<RawBox> mergeDetectionsIntoLines(
    const std::vector<RawBox>& boxes,
    bool horizontal,
    int width,
    int height)
{
    const auto thickOf = [horizontal](double x0, double y0, double x1, double y1) noexcept {
        return horizontal ? (y1 - y0) : (x1 - x0);
    };
    const auto spanOf = [horizontal](const RawBox& b) noexcept {
        return horizontal ? (b.x1 - b.x0) : (b.y1 - b.y0);
    };
    const auto centerOf = [horizontal](const RawBox& b) noexcept {
        return horizontal ? (b.y0 + b.y1) * 0.5 : (b.x0 + b.x1) * 0.5;
    };

    std::vector<double> elongatedThicks;
    std::vector<double> allThicks;
    allThicks.reserve(boxes.size());
    for (const auto& b : boxes) {
        const double t = thickOf(b.x0, b.y0, b.x1, b.y1);
        allThicks.push_back(t);
        if (spanOf(b) >= t * 1.2) {
            elongatedThicks.push_back(t);
        }
    }
    const double medThick = std::max(
        8.0,
        quantileOf(elongatedThicks.size() >= 2 ? std::move(elongatedThicks) : std::move(allThicks), 0.5, 24.0));

    std::vector<RawBox> ordered = boxes;
    std::sort(ordered.begin(), ordered.end(), [&spanOf](const RawBox& a, const RawBox& b) {
        return spanOf(a) > spanOf(b);
    });

    std::vector<LineCluster> clusters;
    const auto addToCluster = [](LineCluster& c, const RawBox& b) {
        const double area = std::max(1.0, (b.x1 - b.x0) * (b.y1 - b.y0));
        const double bcx = (b.x0 + b.x1) * 0.5;
        const double bcy = (b.y0 + b.y1) * 0.5;
        c.x0 = std::min(c.x0, b.x0);
        c.y0 = std::min(c.y0, b.y0);
        c.x1 = std::max(c.x1, b.x1);
        c.y1 = std::max(c.y1, b.y1);
        c.cxWeighted = (c.cxWeighted * c.areaSum + bcx * area) / (c.areaSum + area);
        c.cyWeighted = (c.cyWeighted * c.areaSum + bcy * area) / (c.areaSum + area);
        c.areaSum += area;
        ++c.count;
    };

    for (const auto& b : ordered) {
        const double bCenter = centerOf(b);
        const double bThick = thickOf(b.x0, b.y0, b.x1, b.y1);
        LineCluster* bestCluster = nullptr;
        double bestDist = std::numeric_limits<double>::infinity();

        for (auto& c : clusters) {
            const double cCenter = horizontal ? c.cyWeighted : c.cxWeighted;
            const double dist = std::abs(bCenter - cCenter);
            const double ov = horizontal
                ? std::max(0.0, std::min(b.y1, c.y1) - std::max(b.y0, c.y0))
                : std::max(0.0, std::min(b.x1, c.x1) - std::max(b.x0, c.x0));
            const double cThick = thickOf(c.x0, c.y0, c.x1, c.y1);
            const double minT = std::max(1.0, std::min(bThick, cThick));
            const double ovRatio = ov / minT;

            const double mergedThick = horizontal
                ? (std::max(c.y1, b.y1) - std::min(c.y0, b.y0))
                : (std::max(c.x1, b.x1) - std::min(c.x0, b.x0));
            const double maxAllowedThick = std::max(medThick * 1.65, std::max(bThick, cThick) * 1.18);
            if (mergedThick > maxAllowedThick) {
                continue;
            }
            if ((dist <= medThick * 0.46 || ovRatio >= 0.56) && dist < bestDist) {
                bestDist = dist;
                bestCluster = &c;
            }
        }

        if (bestCluster) {
            addToCluster(*bestCluster, b);
        } else {
            const double area = std::max(1.0, (b.x1 - b.x0) * (b.y1 - b.y0));
            clusters.push_back({
                b.x0, b.y0, b.x1, b.y1, area,
                (b.x0 + b.x1) * 0.5, (b.y0 + b.y1) * 0.5, 1
            });
        }
    }

    std::sort(clusters.begin(), clusters.end(), [horizontal](const LineCluster& a, const LineCluster& b) {
        return horizontal ? (a.cyWeighted < b.cyWeighted) : (a.cxWeighted < b.cxWeighted);
    });

    std::vector<LineCluster> merged;
    for (const auto& c : clusters) {
        if (!merged.empty()) {
            auto& prev = merged.back();
            const double dist = std::abs(
                (horizontal ? c.cyWeighted : c.cxWeighted)
                - (horizontal ? prev.cyWeighted : prev.cxWeighted));
            const double combinedThick = horizontal
                ? (std::max(prev.y1, c.y1) - std::min(prev.y0, c.y0))
                : (std::max(prev.x1, c.x1) - std::min(prev.x0, c.x0));
            if (dist <= medThick * 0.44 && combinedThick <= medThick * 1.6) {
                const double totalA = prev.areaSum + c.areaSum;
                prev.cxWeighted = (prev.cxWeighted * prev.areaSum + c.cxWeighted * c.areaSum) / totalA;
                prev.cyWeighted = (prev.cyWeighted * prev.areaSum + c.cyWeighted * c.areaSum) / totalA;
                prev.x0 = std::min(prev.x0, c.x0);
                prev.y0 = std::min(prev.y0, c.y0);
                prev.x1 = std::max(prev.x1, c.x1);
                prev.y1 = std::max(prev.y1, c.y1);
                prev.areaSum = totalA;
                prev.count += c.count;
                continue;
            }
        }
        merged.push_back(c);
    }

    std::vector<RawBox> result;
    result.reserve(merged.size());
    for (const auto& c : merged) {
        result.push_back({
            clampD(c.x0, 0.0, static_cast<double>(width - 1)),
            clampD(c.y0, 0.0, static_cast<double>(height - 1)),
            clampD(c.x1, 0.0, static_cast<double>(width - 1)),
            clampD(c.y1, 0.0, static_cast<double>(height - 1)),
            1.0
        });
    }

    for (std::size_t i = 1; i < result.size(); ++i) {
        auto& prev = result[i - 1];
        auto& cur = result[i];
        if (horizontal) {
            const double ov = prev.y1 - cur.y0;
            const double minH = std::min(prev.y1 - prev.y0, cur.y1 - cur.y0);
            if (ov > 0.0 && ov < minH * 0.4) {
                const double mid = (prev.y1 + cur.y0) * 0.5;
                prev.y1 = mid - 0.5;
                cur.y0 = mid + 0.5;
            }
        } else {
            const double ov = prev.x1 - cur.x0;
            const double minW = std::min(prev.x1 - prev.x0, cur.x1 - cur.x0);
            if (ov > 0.0 && ov < minW * 0.4) {
                const double mid = (prev.x1 + cur.x0) * 0.5;
                prev.x1 = mid - 0.5;
                cur.x0 = mid + 0.5;
            }
        }
    }
    return result;
}

void splitMergedBoxByProbValley(
    const RawBox& box,
    const float* prob,
    int tw,
    int th,
    bool horizontal,
    double medThick,
    int depth,
    std::vector<RawBox>& out)
{
    const double thick = horizontal ? (box.y1 - box.y0) : (box.x1 - box.x0);
    if (depth >= 4 || thick <= medThick * 1.85) {
        out.push_back(box);
        return;
    }

    const int u0 = clampI(static_cast<int>(std::floor(horizontal ? box.y0 : box.x0)), 0, (horizontal ? th : tw) - 1);
    const int u1 = clampI(static_cast<int>(std::ceil(horizontal ? box.y1 : box.x1)), 0, (horizontal ? th : tw) - 1);
    const int v0 = clampI(static_cast<int>(std::floor(horizontal ? box.x0 : box.y0)), 0, (horizontal ? tw : th) - 1);
    const int v1 = clampI(static_cast<int>(std::ceil(horizontal ? box.x1 : box.y1)), 0, (horizontal ? tw : th) - 1);
    const int len = u1 - u0 + 1;
    if (len < 12) {
        out.push_back(box);
        return;
    }

    std::vector<double> prof(static_cast<std::size_t>(len), 0.0);
    if (horizontal) {
        for (int y = u0; y <= u1; ++y) {
            double s = 0.0;
            const int rowOff = y * tw;
            for (int x = v0; x <= v1; ++x) s += static_cast<double>(prob[rowOff + x]);
            prof[static_cast<std::size_t>(y - u0)] = s;
        }
    } else {
        for (int x = u0; x <= u1; ++x) {
            double s = 0.0;
            for (int y = v0; y <= v1; ++y) s += static_cast<double>(prob[y * tw + x]);
            prof[static_cast<std::size_t>(x - u0)] = s;
        }
    }

    const int margin = std::max(4, static_cast<int>(std::lround(medThick * 0.42)));
    const int lo = margin;
    const int hi = len - 1 - margin;
    if (lo >= hi) {
        out.push_back(box);
        return;
    }

    int bestI = -1;
    double bestRatio = std::numeric_limits<double>::infinity();
    for (int i = lo; i <= hi; ++i) {
        double lPeak = 0.0;
        for (int k = 0; k < i; ++k) lPeak = std::max(lPeak, prof[static_cast<std::size_t>(k)]);
        double rPeak = 0.0;
        for (int k = i + 1; k < len; ++k) rPeak = std::max(rPeak, prof[static_cast<std::size_t>(k)]);
        const double ref = std::min(lPeak, rPeak);
        if (ref <= 0.0) continue;
        const double ratio = prof[static_cast<std::size_t>(i)] / ref;
        if (ratio < bestRatio) {
            bestRatio = ratio;
            bestI = i;
        }
    }

    if (bestI < 0 || bestRatio > 0.58) {
        out.push_back(box);
        return;
    }

    const double cut = static_cast<double>(u0 + bestI);
    RawBox first = box;
    RawBox second = box;
    if (horizontal) {
        first.y1 = cut - 0.5;
        second.y0 = cut + 0.5;
    } else {
        first.x1 = cut - 0.5;
        second.x0 = cut + 0.5;
    }
    splitMergedBoxByProbValley(first, prob, tw, th, horizontal, medThick, depth + 1, out);
    splitMergedBoxByProbValley(second, prob, tw, th, horizontal, medThick, depth + 1, out);
}

struct ScaleRunResult {
    std::vector<RawBox> rawBoxes;
    cv::Mat prob;
    int tw = 0;
    int th = 0;
};

std::optional<ScaleRunResult> runOnnxAtScale(
    const cv::Mat& srcRgb8,
    int maxSide,
    const QString& detModelPath)
{
    ScaleRunResult run;
    if (!book_algo::inferTextProbAtScale(srcRgb8, maxSide, detModelPath, run.prob, run.tw, run.th)) {
        return std::nullopt;
    }
    const int tw = run.tw;
    const int th = run.th;
    const float* prob = run.prob.ptr<float>();

    constexpr float kBinThresh = 0.30f;
    constexpr double kBoxThresh = 0.50;
    cv::Mat bin(th, tw, CV_8UC1);
    std::uint8_t* binData = bin.data;
    const int plane = tw * th;
    for (int i = 0; i < plane; ++i) {
        binData[i] = (prob[i] > kBinThresh) ? 255 : 0;
    }

    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(bin, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    for (const auto& cnt : contours) {
        const cv::Rect rect = cv::boundingRect(cnt);
        if (std::min(rect.width, rect.height) < 4) {
            continue;
        }
        double sumP = 0.0;
        int cntP = 0;
        const int yEnd = rect.y + rect.height;
        const int xEnd = rect.x + rect.width;
        for (int y = rect.y; y < yEnd; ++y) {
            const int rowOff = y * tw;
            for (int x = rect.x; x < xEnd; ++x) {
                const float p = prob[rowOff + x];
                if (p > kBinThresh) {
                    sumP += static_cast<double>(p);
                    ++cntP;
                }
            }
        }
        const double score = (cntP > 0) ? (sumP / static_cast<double>(cntP)) : 0.0;
        if (score < kBoxThresh) {
            continue;
        }

        const double cArea = std::max(1.0, cv::contourArea(cnt));
        const double cPerim = std::max(1.0, cv::arcLength(cnt, true));
        const double baseExpand = (cArea * 1.18) / cPerim;
        const bool isVert = static_cast<double>(rect.height) > static_cast<double>(rect.width) * 1.2;
        const bool isHoriz = static_cast<double>(rect.width) > static_cast<double>(rect.height) * 1.2;
        const double padX = isVert ? std::min(baseExpand * 0.85, static_cast<double>(rect.width) * 0.38) : baseExpand * 1.15;
        const double padY = isHoriz ? std::min(baseExpand * 0.85, static_cast<double>(rect.height) * 0.38) : baseExpand * 1.15;

        run.rawBoxes.push_back({
            clampD(static_cast<double>(rect.x) - padX, 0.0, static_cast<double>(tw - 1)),
            clampD(static_cast<double>(rect.y) - padY, 0.0, static_cast<double>(th - 1)),
            clampD(static_cast<double>(rect.x + rect.width) + padX, 0.0, static_cast<double>(tw - 1)),
            clampD(static_cast<double>(rect.y + rect.height) + padY, 0.0, static_cast<double>(th - 1)),
            score
        });
    }
    return run;
}

std::optional<BookTextLayoutResult> detectTextLayoutWithOnnx(
    const core::PaintDevice& srcDevice,
    const QSize& srcSize,
    const QString& detModelPath)
{
    const QString resolved = detModelPath.isEmpty() ? book_algo::resolveDefaultDetModelPath() : detModelPath;
    if (resolved.isEmpty()) {
        return std::nullopt;
    }

    const int maxDim = std::max(srcSize.width(), srcSize.height());
    const cv::Mat rgb = book_algo::readDeviceAsRgb8(srcDevice, srcSize, maxDim > 1100 ? 960 : 736, 255);
    if (rgb.empty()) {
        return std::nullopt;
    }

    auto run = runOnnxAtScale(rgb, 736, resolved);
    if (!run) {
        return std::nullopt;
    }

    if (maxDim > 1100 && run->rawBoxes.size() >= 6) {
        std::vector<double> shortSides;
        shortSides.reserve(run->rawBoxes.size());
        for (const auto& b : run->rawBoxes) {
            shortSides.push_back(std::min(b.x1 - b.x0, b.y1 - b.y0));
        }
        if (quantileOf(std::move(shortSides), 0.5, 20.0) < 13.0) {
            if (auto fine = runOnnxAtScale(rgb, 960, resolved)) {
                if (fine->rawBoxes.size() >= run->rawBoxes.size()) {
                    run = std::move(fine);
                }
            }
        }
    }

    BookTextLayoutResult res;
    res.engine = QStringLiteral("onnx");
    if (run->rawBoxes.empty()) {
        res.direction = BookTextDirection::Unknown;
        res.confidence = 0.0;
        return res;
    }

    const auto deduped = removeContainedBoxes(run->rawBoxes);
    const auto mainBoxes = isolateMainTextCluster(deduped, run->tw, run->th);
    const auto [direction, confidence] = inferDirectionFromDetections(mainBoxes);
    if (direction == BookTextDirection::Unknown) {
        res.direction = BookTextDirection::Unknown;
        res.confidence = 0.0;
        return res;
    }

    const bool horizontal = (direction == BookTextDirection::Horizontal);
    const auto mergedLines = mergeDetectionsIntoLines(mainBoxes, horizontal, run->tw, run->th);
    if (mergedLines.empty()) {
        res.direction = BookTextDirection::Unknown;
        res.confidence = 0.0;
        return res;
    }

    std::vector<double> lineThicks;
    lineThicks.reserve(mergedLines.size());
    for (const auto& b : mergedLines) {
        lineThicks.push_back(horizontal ? (b.y1 - b.y0) : (b.x1 - b.x0));
    }
    const double medLineThick = std::max(10.0, quantileOf(std::move(lineThicks), 0.5, 24.0));

    std::vector<RawBox> lineBoxes;
    lineBoxes.reserve(mergedLines.size() + 4);
    const float* probPtr = run->prob.ptr<float>();
    for (const auto& box : mergedLines) {
        splitMergedBoxByProbValley(box, probPtr, run->tw, run->th, horizontal, medLineThick, 0, lineBoxes);
    }

    // 横向自上而下，竖向按古籍习惯自右向左
    std::sort(lineBoxes.begin(), lineBoxes.end(), [horizontal](const RawBox& a, const RawBox& b) {
        return horizontal
            ? ((a.y0 + a.y1) * 0.5 < (b.y0 + b.y1) * 0.5)
            : ((b.x0 + b.x1) * 0.5 < (a.x0 + a.x1) * 0.5);
    });

    res.direction = direction;
    res.confidence = confidence;
    res.boxes.reserve(lineBoxes.size());
    const double invW = 1.0 / static_cast<double>(std::max(1, run->tw));
    const double invH = 1.0 / static_cast<double>(std::max(1, run->th));
    for (std::size_t idx = 0; idx < lineBoxes.size(); ++idx) {
        const auto& r = lineBoxes[idx];
        res.boxes.push_back({
            QRectF(
                clampD(r.x0 * invW, 0.0, 1.0),
                clampD(r.y0 * invH, 0.0, 1.0),
                clampD((r.x1 - r.x0) * invW, 0.0, 1.0),
                clampD((r.y1 - r.y0) * invH, 0.0, 1.0)),
            static_cast<int>(idx) + 1
        });
    }
    return res;
}

// ============================================================================
// Part B: 传统 CV 版面分析引擎（移植自 xuandu textLayout.ts）
// ============================================================================

struct IntRect {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
};

struct CvComponent {
    int id = 0;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int area = 0;
};

struct Band {
    int u0 = 0;
    int u1 = 0;
};

struct LineSegment {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    double cx = 0.0;
    double cy = 0.0;
    int length = 0;
};

int otsuFromHistogram(const std::array<std::uint32_t, 256>& hist, std::uint64_t total, int startBin = 0)
{
    if (total == 0) {
        return 32;
    }
    double sum = 0.0;
    for (int i = startBin; i < 256; ++i) {
        sum += static_cast<double>(i) * static_cast<double>(hist[static_cast<std::size_t>(i)]);
    }
    double sumB = 0.0;
    double wB = 0.0;
    double maxVar = -1.0;
    int threshold = 32;
    const double totalD = static_cast<double>(total);
    for (int i = startBin; i < 256; ++i) {
        wB += static_cast<double>(hist[static_cast<std::size_t>(i)]);
        if (wB == 0.0) continue;
        const double wF = totalD - wB;
        if (wF == 0.0) break;
        sumB += static_cast<double>(i) * static_cast<double>(hist[static_cast<std::size_t>(i)]);
        const double mB = sumB / wB;
        const double mF = (sum - sumB) / wF;
        const double diff = mB - mF;
        const double between = wB * wF * diff * diff;
        if (between > maxVar) {
            maxVar = between;
            threshold = i;
        }
    }
    return threshold;
}

std::vector<double> smooth1D(const std::vector<double>& values, int radius)
{
    if (radius <= 0 || values.empty()) {
        return values;
    }
    const int n = static_cast<int>(values.size());
    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    double acc = 0.0;
    const int win = std::min(n, radius + 1);
    for (int i = 0; i < win; ++i) acc += values[static_cast<std::size_t>(i)];
    for (int i = 0; i < n; ++i) {
        const int left = i - radius;
        const int right = i + radius;
        const int lo = std::max(0, left);
        const int hi = std::min(n - 1, right);
        if (i > 0) {
            if (right < n) acc += values[static_cast<std::size_t>(right)];
            if (left - 1 >= 0) acc -= values[static_cast<std::size_t>(left - 1)];
        }
        out[static_cast<std::size_t>(i)] = acc / static_cast<double>(hi - lo + 1);
    }
    return out;
}

std::vector<int> mergeClosePositions(std::vector<int> positions, int tolerance)
{
    if (positions.empty()) {
        return {};
    }
    std::sort(positions.begin(), positions.end());
    std::vector<int> out;
    int groupSum = positions[0];
    int groupCount = 1;
    int prevVal = positions[0];
    for (std::size_t i = 1; i < positions.size(); ++i) {
        if (positions[i] - prevVal <= tolerance) {
            groupSum += positions[i];
            ++groupCount;
        } else {
            out.push_back(static_cast<int>(std::lround(static_cast<double>(groupSum) / static_cast<double>(groupCount))));
            groupSum = positions[i];
            groupCount = 1;
        }
        prevVal = positions[i];
    }
    out.push_back(static_cast<int>(std::lround(static_cast<double>(groupSum) / static_cast<double>(groupCount))));
    return out;
}

cv::Mat createLineKernel(int length, double angleDeg, bool vertical)
{
    const double rad = angleDeg * kPi / 180.0;
    const double dx = vertical ? std::sin(rad) * static_cast<double>(length - 1) : std::cos(rad) * static_cast<double>(length - 1);
    const double dy = vertical ? std::cos(rad) * static_cast<double>(length - 1) : std::sin(rad) * static_cast<double>(length - 1);
    const int kw = std::max(1, static_cast<int>(std::ceil(std::abs(dx))) + 1);
    const int kh = std::max(1, static_cast<int>(std::ceil(std::abs(dy))) + 1);
    cv::Mat kernel = cv::Mat::zeros(kh, kw, CV_8UC1);
    const int x0 = (dx >= 0.0) ? 0 : (kw - 1);
    const int y0 = (dy >= 0.0) ? 0 : (kh - 1);
    const int x1 = (dx >= 0.0) ? (kw - 1) : 0;
    const int y1 = (dy >= 0.0) ? (kh - 1) : 0;
    cv::line(kernel, cv::Point(x0, y0), cv::Point(x1, y1), cv::Scalar(1), 1);
    return kernel;
}

std::pair<cv::Mat, std::vector<LineSegment>> detectMultiAngleLines(
    const cv::Mat& inkMask,
    bool vertical,
    int minLength,
    int maxThickness,
    const std::vector<double>& angles)
{
    const int height = inkMask.rows;
    const int width = inkMask.cols;
    cv::Mat unionMask = cv::Mat::zeros(height, width, CV_8UC1);
    cv::Mat tmpClose;
    cv::Mat opened;

    for (double angle : angles) {
        const cv::Mat bridgeK = createLineKernel(3, angle, vertical);
        const cv::Mat openK = createLineKernel(minLength, angle, vertical);
        cv::morphologyEx(inkMask, tmpClose, cv::MORPH_CLOSE, bridgeK);
        cv::morphologyEx(tmpClose, opened, cv::MORPH_OPEN, openK);
        cv::bitwise_or(unionMask, opened, unionMask);
    }

    cv::Mat validMask = cv::Mat::zeros(height, width, CV_8UC1);
    cv::Mat labels;
    cv::Mat stats;
    cv::Mat centroids;
    const int count = cv::connectedComponentsWithStats(unionMask, labels, stats, centroids);

    std::unordered_set<int> validIds;
    std::vector<LineSegment> segments;
    for (int i = 1; i < count; ++i) {
        const int x = stats.at<int>(i, cv::CC_STAT_LEFT);
        const int y = stats.at<int>(i, cv::CC_STAT_TOP);
        const int w = stats.at<int>(i, cv::CC_STAT_WIDTH);
        const int h = stats.at<int>(i, cv::CC_STAT_HEIGHT);
        const int area = stats.at<int>(i, cv::CC_STAT_AREA);
        const int span = vertical ? h : w;
        if (span < minLength) continue;
        const double avgThick = static_cast<double>(area) / static_cast<double>(std::max(1, span));
        const int perpSpan = vertical ? w : h;
        if (avgThick <= static_cast<double>(maxThickness)
            && static_cast<double>(span) / std::max(1.0, avgThick) >= 9.0
            && static_cast<double>(perpSpan) <= static_cast<double>(span) * 0.25) {
            validIds.insert(i);
            segments.push_back({
                x, y, x + w - 1, y + h - 1,
                centroids.at<double>(i, 0),
                centroids.at<double>(i, 1),
                span
            });
        }
    }

    if (!validIds.empty()) {
        for (int y = 0; y < height; ++y) {
            const int* lblRow = labels.ptr<int>(y);
            std::uint8_t* dstRow = validMask.ptr<std::uint8_t>(y);
            for (int x = 0; x < width; ++x) {
                if (validIds.count(lblRow[x]) > 0) {
                    dstRow[x] = 255;
                }
            }
        }
        const cv::Mat dilateK = cv::getStructuringElement(
            cv::MORPH_RECT,
            cv::Size(vertical ? 3 : 1, vertical ? 1 : 3));
        cv::dilate(validMask, validMask, dilateK);
    }

    return {std::move(validMask), std::move(segments)};
}

std::vector<CvComponent> isolateMainDocumentRegion(
    const cv::Mat& textInk,
    const std::vector<CvComponent>& comps)
{
    const int height = textInk.rows;
    const int width = textInk.cols;
    const int minDim = std::min(width, height);
    const int blurSize = std::min(55, std::max(19, 2 * static_cast<int>(std::lround(minDim * 0.028)) + 1));

    cv::Mat density;
    cv::blur(textInk, density, cv::Size(blurSize, blurSize));
    std::array<std::uint32_t, 256> densHist{};
    std::uint64_t posCount = 0;
    const std::uint8_t* densPtr = density.ptr<std::uint8_t>();
    const int totalPx = width * height;
    for (int i = 0; i < totalPx; ++i) {
        const std::uint8_t v = densPtr[i];
        if (v >= 14) {
            ++densHist[v];
            ++posCount;
        }
    }
    int p90 = 90;
    if (posCount > 0) {
        const double target = static_cast<double>(posCount) * 0.9;
        double acc = 0.0;
        for (int v = 14; v < 256; ++v) {
            acc += static_cast<double>(densHist[static_cast<std::size_t>(v)]);
            if (acc >= target) {
                p90 = v;
                break;
            }
        }
    }
    const int densThresh = clampI(static_cast<int>(std::lround(p90 * 0.42)), 24, 68);
    cv::Mat mask;
    cv::threshold(density, mask, static_cast<double>(densThresh), 255.0, cv::THRESH_BINARY);

    cv::Mat labels;
    cv::Mat stats;
    cv::Mat centroids;
    const int count = cv::connectedComponentsWithStats(mask, labels, stats, centroids);
    if (count <= 2) {
        return comps;
    }

    struct Region {
        int id = 0;
        int x = 0, y = 0, w = 0, h = 0, area = 0;
        int ink = 0;
    };
    std::vector<Region> regions;
    regions.reserve(static_cast<std::size_t>(count - 1));
    std::unordered_map<int, std::size_t> idToIdx;
    for (int i = 1; i < count; ++i) {
        idToIdx[i] = regions.size();
        regions.push_back({
            i,
            stats.at<int>(i, cv::CC_STAT_LEFT),
            stats.at<int>(i, cv::CC_STAT_TOP),
            stats.at<int>(i, cv::CC_STAT_WIDTH),
            stats.at<int>(i, cv::CC_STAT_HEIGHT),
            stats.at<int>(i, cv::CC_STAT_AREA),
            0
        });
    }

    int totalInk = 0;
    for (const auto& c : comps) {
        const int cx = clampI(c.x + c.w / 2, 0, width - 1);
        const int cy = clampI(c.y + c.h / 2, 0, height - 1);
        const int lbl = labels.at<int>(cy, cx);
        auto it = idToIdx.find(lbl);
        if (it != idToIdx.end()) {
            regions[it->second].ink += c.area;
        }
        totalInk += c.area;
    }

    std::sort(regions.begin(), regions.end(), [](const Region& a, const Region& b) {
        return a.ink > b.ink;
    });
    if (regions.empty() || totalInk <= 0) {
        return comps;
    }

    std::vector<bool> picked(regions.size(), false);
    picked[0] = true;
    const int mainInk = regions[0].ink;

    bool changed = true;
    while (changed) {
        changed = false;
        int bx0 = width, by0 = height, bx1 = 0, by1 = 0;
        for (std::size_t i = 0; i < regions.size(); ++i) {
            if (!picked[i]) continue;
            bx0 = std::min(bx0, regions[i].x);
            by0 = std::min(by0, regions[i].y);
            bx1 = std::max(bx1, regions[i].x + regions[i].w);
            by1 = std::max(by1, regions[i].y + regions[i].h);
        }
        const double boxW = static_cast<double>(std::max(1, bx1 - bx0));
        const double boxH = static_cast<double>(std::max(1, by1 - by0));

        for (std::size_t i = 1; i < regions.size(); ++i) {
            if (picked[i] || static_cast<double>(regions[i].ink) < static_cast<double>(mainInk) * 0.14) {
                continue;
            }
            const auto& r = regions[i];
            const int ovV = std::max(0, std::min(by1, r.y + r.h) - std::max(by0, r.y));
            const double vOverlap = static_cast<double>(ovV) / std::max(1.0, std::min(boxH, static_cast<double>(r.h)));
            const int hGap = std::max({0, r.x - bx1, bx0 - (r.x + r.w)});
            if (vOverlap > 0.45 && static_cast<double>(hGap) < static_cast<double>(width) * 0.14) {
                picked[i] = true;
                changed = true;
                continue;
            }
            const int ovH = std::max(0, std::min(bx1, r.x + r.w) - std::max(bx0, r.x));
            const double hOverlap = static_cast<double>(ovH) / std::max(1.0, std::min(boxW, static_cast<double>(r.w)));
            const int vGap = std::max({0, r.y - by1, by0 - (r.y + r.h)});
            if (hOverlap > 0.45 && static_cast<double>(vGap) < static_cast<double>(height) * 0.08
                && static_cast<double>(r.h) > static_cast<double>(height) * 0.07) {
                picked[i] = true;
                changed = true;
            }
        }
    }

    int coreArea = 0;
    int coreInk = 0;
    std::unordered_set<int> chosenIds;
    int cx0 = width, cy0 = height, cx1 = 0, cy1 = 0;
    for (std::size_t i = 0; i < regions.size(); ++i) {
        if (!picked[i]) continue;
        coreArea += regions[i].area;
        coreInk += regions[i].ink;
        chosenIds.insert(regions[i].id);
        cx0 = std::min(cx0, regions[i].x);
        cy0 = std::min(cy0, regions[i].y);
        cx1 = std::max(cx1, regions[i].x + regions[i].w);
        cy1 = std::max(cy1, regions[i].y + regions[i].h);
    }

    if (static_cast<double>(coreArea) < static_cast<double>(totalPx) * 0.08
        || static_cast<double>(coreInk) < static_cast<double>(totalInk) * 0.52) {
        return comps;
    }

    const int margin = std::max(6, static_cast<int>(std::lround(minDim * 0.01)));
    cx0 -= margin;
    cy0 -= margin;
    cx1 += margin;
    cy1 += margin;

    std::vector<CvComponent> kept;
    kept.reserve(comps.size());
    for (const auto& c : comps) {
        const int px = clampI(c.x + c.w / 2, 0, width - 1);
        const int py = clampI(c.y + c.h / 2, 0, height - 1);
        if (chosenIds.count(labels.at<int>(py, px)) > 0
            || (px >= cx0 && px <= cx1 && py >= cy0 && py <= cy1)) {
            kept.push_back(c);
        }
    }
    return kept.size() >= 2 ? kept : comps;
}

std::vector<IntRect> mergeIntoCharBoxes(const std::vector<CvComponent>& comps, double charSize)
{
    const double maxUnion = charSize * 1.28;
    const double maxGap = std::max(3.0, charSize * 0.38);
    std::vector<IntRect> boxes;
    boxes.reserve(comps.size());
    for (const auto& c : comps) {
        if (static_cast<double>(c.w) <= charSize * 2.5 && static_cast<double>(c.h) <= charSize * 2.5) {
            boxes.push_back({c.x, c.y, c.x + c.w - 1, c.y + c.h - 1});
        }
    }
    if (boxes.size() > 2500) {
        return boxes;
    }

    const std::size_t n = boxes.size();
    std::vector<std::size_t> parent(n);
    std::vector<std::size_t> order(n);
    for (std::size_t i = 0; i < n; ++i) {
        parent[i] = i;
        order[i] = i;
    }
    const auto find = [&parent](std::size_t i) {
        while (parent[i] != i) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    };

    std::sort(order.begin(), order.end(), [&boxes](std::size_t a, std::size_t b) {
        return boxes[a].x0 < boxes[b].x0;
    });

    std::vector<IntRect> merged = boxes;
    for (std::size_t idx = 0; idx < n; ++idx) {
        const std::size_t ri = find(order[idx]);
        auto& a = merged[ri];
        for (std::size_t jdx = idx + 1; jdx < n; ++jdx) {
            const std::size_t rj = find(order[jdx]);
            if (ri == rj) continue;
            const auto& b = merged[rj];
            if (static_cast<double>(b.x0 - a.x1) > maxGap) break;
            const int gapX = std::max({0, b.x0 - a.x1, a.x0 - b.x1});
            const int gapY = std::max({0, b.y0 - a.y1, a.y0 - b.y1});
            if (static_cast<double>(gapX) > maxGap || static_cast<double>(gapY) > maxGap) continue;
            const int ux0 = std::min(a.x0, b.x0);
            const int uy0 = std::min(a.y0, b.y0);
            const int ux1 = std::max(a.x1, b.x1);
            const int uy1 = std::max(a.y1, b.y1);
            if (static_cast<double>(ux1 - ux0 + 1) <= maxUnion && static_cast<double>(uy1 - uy0 + 1) <= maxUnion) {
                parent[rj] = ri;
                a = {ux0, uy0, ux1, uy1};
            }
        }
    }

    std::vector<IntRect> out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (find(i) == i) {
            out.push_back(merged[i]);
        }
    }
    return out;
}

double computeNeighborDirectionScore(const std::vector<IntRect>& charBoxes, double charSize)
{
    std::vector<IntRect> valid;
    for (const auto& b : charBoxes) {
        const double w = static_cast<double>(b.x1 - b.x0 + 1);
        const double h = static_cast<double>(b.y1 - b.y0 + 1);
        if (std::max(w, h) >= std::max(4.0, charSize * 0.25)
            && w <= charSize * 2.4 && h <= charSize * 2.4) {
            valid.push_back(b);
        }
    }
    if (valid.size() < 2) {
        return 0.0;
    }

    const std::size_t step = (valid.size() > 600) ? ((valid.size() + 599) / 600) : 1;
    std::vector<IntRect> sample;
    for (std::size_t i = 0; i < valid.size(); i += step) {
        sample.push_back(valid[i]);
    }

    const double maxSearchDist = charSize * 3.0;
    const double tolMargin = charSize * 0.08;
    int hVotes = 0;
    int vVotes = 0;
    std::vector<double> hGaps;
    std::vector<double> vGaps;

    for (std::size_t i = 0; i < sample.size(); ++i) {
        const auto& a = sample[i];
        const double aw = static_cast<double>(a.x1 - a.x0 + 1);
        const double ah = static_cast<double>(a.y1 - a.y0 + 1);
        const double acx = static_cast<double>(a.x0 + a.x1) * 0.5;
        const double acy = static_cast<double>(a.y0 + a.y1) * 0.5;
        double bestH = std::numeric_limits<double>::infinity();
        double bestV = std::numeric_limits<double>::infinity();

        for (std::size_t j = 0; j < sample.size(); ++j) {
            if (i == j) continue;
            const auto& b = sample[j];
            const double bw = static_cast<double>(b.x1 - b.x0 + 1);
            const double bh = static_cast<double>(b.y1 - b.y0 + 1);
            const double bcx = static_cast<double>(b.x0 + b.x1) * 0.5;
            const double bcy = static_cast<double>(b.y0 + b.y1) * 0.5;
            if (std::abs(acx - bcx) > maxSearchDist || std::abs(acy - bcy) > maxSearchDist) continue;

            const double vOv = static_cast<double>(std::min(a.y1, b.y1) - std::max(a.y0, b.y0) + 1);
            const double hOv = static_cast<double>(std::min(a.x1, b.x1) - std::max(a.x0, b.x0) + 1);
            if (vOv >= std::min(ah, bh) * 0.35) {
                const double gapX = static_cast<double>(std::max({0, b.x0 - a.x1, a.x0 - b.x1}));
                const double distX = std::abs(acx - bcx);
                if (distX >= std::min(aw, bw) * 0.5 && gapX < bestH) bestH = gapX;
            }
            if (hOv >= std::min(aw, bw) * 0.35) {
                const double gapY = static_cast<double>(std::max({0, b.y0 - a.y1, a.y0 - b.y1}));
                const double distY = std::abs(acy - bcy);
                if (distY >= std::min(ah, bh) * 0.5 && gapY < bestV) bestV = gapY;
            }
        }

        if (std::isfinite(bestH)) hGaps.push_back(bestH);
        if (std::isfinite(bestV)) vGaps.push_back(bestV);
        if (bestH + tolMargin < bestV) ++hVotes;
        else if (bestV + tolMargin < bestH) ++vVotes;
    }

    const int voteTotal = hVotes + vVotes;
    const double voteScore = (voteTotal > 0) ? static_cast<double>(hVotes - vVotes) / static_cast<double>(voteTotal) : 0.0;

    double gapScore = 0.0;
    if (hGaps.size() >= 3 && vGaps.size() >= 3) {
        const double medH = quantileOf(std::move(hGaps), 0.5, charSize);
        const double medV = quantileOf(std::move(vGaps), 0.5, charSize);
        gapScore = clampD((medV - medH) / std::max(charSize * 0.4, medH + medV), -1.0, 1.0);
    } else if (hGaps.size() >= 3 && vGaps.size() < 2) {
        gapScore = 0.85;
    } else if (vGaps.size() >= 3 && hGaps.size() < 2) {
        gapScore = -0.85;
    }
    return clampD(voteScore * 0.72 + gapScore * 0.28, -1.0, 1.0);
}

double profileLineQuality(const std::vector<double>& profile, double charSize)
{
    const int n = static_cast<int>(profile.size());
    if (n < 4) return 0.0;
    const auto smoothed = smooth1D(profile, std::max(1, static_cast<int>(std::lround(charSize * 0.05))));
    std::vector<double> pos;
    double sum = 0.0;
    for (double v : smoothed) {
        sum += v;
        if (v > 0.0) pos.push_back(v);
    }
    if (pos.empty() || sum <= 0.0) return 0.0;

    const double p85 = quantileOf(std::move(pos), 0.85, 1.0);
    const double lowThresh = std::max(0.5, p85 * 0.14);
    const double minPeakW = std::max(3.0, charSize * 0.32);
    const double maxPeakW = charSize * 2.45;

    int firstActive = -1;
    int lastActive = -1;
    for (int i = 0; i < n; ++i) {
        if (smoothed[static_cast<std::size_t>(i)] > lowThresh) {
            if (firstActive < 0) firstActive = i;
            lastActive = i;
        }
    }
    if (firstActive < 0 || lastActive <= firstActive) return 0.0;

    double goodPeakInk = 0.0;
    int goodPeakCount = 0;
    int valleyPixels = 0;
    int valleyRuns = 0;
    int peakStart = -1;
    double peakInk = 0.0;
    int valleyLen = 0;
    const int minValleyW = std::max(1, static_cast<int>(std::lround(charSize * 0.08)));

    for (int i = firstActive; i <= lastActive + 1; ++i) {
        const bool active = (i <= lastActive) && (smoothed[static_cast<std::size_t>(i)] > lowThresh);
        if (active) {
            if (valleyLen >= minValleyW) ++valleyRuns;
            valleyLen = 0;
            if (peakStart < 0) {
                peakStart = i;
                peakInk = 0.0;
            }
            peakInk += smoothed[static_cast<std::size_t>(i)];
        } else {
            if (peakStart >= 0) {
                const double pw = static_cast<double>(i - peakStart);
                if (pw >= minPeakW && pw <= maxPeakW) {
                    goodPeakInk += peakInk;
                    ++goodPeakCount;
                }
                peakStart = -1;
                peakInk = 0.0;
            }
            if (i <= lastActive) {
                ++valleyPixels;
                ++valleyLen;
            }
        }
    }

    const double lineInkRatio = goodPeakInk / sum;
    const double span = static_cast<double>(std::max(1, lastActive - firstActive + 1));
    const double valleyRatio = static_cast<double>(valleyPixels) / span;
    const double expectedLines = std::max(2.0, std::min(12.0, span / (charSize * 1.9)));
    const double runFactor = std::min(1.0, static_cast<double>(std::min(valleyRuns, goodPeakCount)) / expectedLines);
    return lineInkRatio * 0.52 + runFactor * 0.28 + std::min(0.6, valleyRatio) * 0.2;
}

struct SlantedProfile {
    std::vector<double> profile;
    int offset = 0;
    double vMid = 0.0;
    double tanA = 0.0;
};

SlantedProfile buildSlantedProfile(
    const std::uint8_t* inkData,
    int width,
    const IntRect& region,
    bool horizontal,
    double angleDeg)
{
    const double tanA = std::tan(angleDeg * kPi / 180.0);
    const int uMin = horizontal ? region.y0 : region.x0;
    const int uMax = horizontal ? region.y1 : region.x1;
    const int vMin = horizontal ? region.x0 : region.y0;
    const int vMax = horizontal ? region.x1 : region.y1;
    const double vMid = static_cast<double>(vMin + vMax) * 0.5;
    const int maxShift = static_cast<int>(std::ceil(std::abs((static_cast<double>(vMax - vMin) * 0.5) * tanA))) + 2;
    const int offset = uMin - maxShift;
    const int len = uMax - uMin + 1 + maxShift * 2;
    std::vector<double> profile(static_cast<std::size_t>(std::max(1, len)), 0.0);

    for (int y = region.y0; y <= region.y1; ++y) {
        const int rowOff = y * width;
        for (int x = region.x0; x <= region.x1; ++x) {
            if (inkData[rowOff + x] == 0) continue;
            const double u = static_cast<double>(horizontal ? y : x);
            const double v = static_cast<double>(horizontal ? x : y);
            const int idx = static_cast<int>(std::lround(u - (v - vMid) * tanA)) - offset;
            if (idx >= 0 && idx < len) {
                profile[static_cast<std::size_t>(idx)] += 1.0;
            }
        }
    }
    return {std::move(profile), offset, vMid, tanA};
}

std::pair<double, double> bestSlantedProfileScore(
    const std::uint8_t* inkData,
    int width,
    const IntRect& region,
    bool horizontal,
    double charSize)
{
    constexpr std::array<double, 5> kAngles{-5.0, -2.5, 0.0, 2.5, 5.0};
    double bestScore = -1.0;
    double bestAngle = 0.0;
    for (double angle : kAngles) {
        const auto sp = buildSlantedProfile(inkData, width, region, horizontal, angle);
        const double score = profileLineQuality(sp.profile, charSize);
        if (score > bestScore + 1e-4
            || (std::abs(score - bestScore) <= 1e-4 && std::abs(angle) < std::abs(bestAngle))) {
            bestScore = score;
            bestAngle = angle;
        }
    }
    return {std::max(0.0, bestScore), bestAngle};
}

double computeProjectionDirectionScore(
    const std::uint8_t* inkData,
    int width,
    const IntRect& region,
    double charSize)
{
    const double rw = static_cast<double>(region.x1 - region.x0 + 1);
    const double rh = static_cast<double>(region.y1 - region.y0 + 1);
    if (rh < charSize * 2.2 && rw > rh * 1.75) return 0.9;
    if (rw < charSize * 2.2 && rh > rw * 1.75) return -0.9;

    const auto countInk = [inkData, width](const IntRect& r) {
        int total = 0;
        for (int y = r.y0; y <= r.y1; ++y) {
            const int rowOff = y * width;
            for (int x = r.x0; x <= r.x1; ++x) {
                if (inkData[rowOff + x] > 0) ++total;
            }
        }
        return total;
    };

    const int totalInk = countInk(region);
    const double gH = bestSlantedProfileScore(inkData, width, region, true, charSize).first;
    const double gV = bestSlantedProfileScore(inkData, width, region, false, charSize).first;
    double hTotal = gH * 0.45;
    double vTotal = gV * 0.45;
    double weight = 0.45;

    if (rw > charSize * 6.0) {
        const int midX = (region.x0 + region.x1) / 2;
        const IntRect leftR{region.x0, region.y0, midX, region.y1};
        const IntRect rightR{midX + 1, region.y0, region.x1, region.y1};
        if (static_cast<double>(countInk(leftR)) > static_cast<double>(totalInk) * 0.15
            && static_cast<double>(countInk(rightR)) > static_cast<double>(totalInk) * 0.15) {
            const double lH = bestSlantedProfileScore(inkData, width, leftR, true, charSize).first;
            const double rH = bestSlantedProfileScore(inkData, width, rightR, true, charSize).first;
            const double lV = bestSlantedProfileScore(inkData, width, leftR, false, charSize).first;
            const double rV = bestSlantedProfileScore(inkData, width, rightR, false, charSize).first;
            hTotal += ((lH + rH) * 0.5) * 0.55;
            vTotal += ((lV + rV) * 0.5) * 0.55;
            weight += 0.55;
        }
    }

    const double hQ = hTotal / weight;
    const double vQ = vTotal / weight;
    const double denom = std::max(0.08, hQ + vQ);
    return clampD((hQ - vQ) / denom, -1.0, 1.0);
}

double computeMorphDirectionScore(const cv::Mat& textInk, double charSize)
{
    const int kLen = std::max(5, static_cast<int>(std::lround(charSize * 1.15)));
    const auto evalAxis = [&](bool horizontal) {
        const cv::Mat kernel = cv::getStructuringElement(
            cv::MORPH_RECT,
            cv::Size(horizontal ? kLen : 1, horizontal ? 1 : kLen));
        cv::Mat closed;
        cv::morphologyEx(textInk, closed, cv::MORPH_CLOSE, kernel);
        cv::Mat labels, stats, centroids;
        const int count = cv::connectedComponentsWithStats(closed, labels, stats, centroids);
        double goodArea = 0.0;
        double totalArea = 0.0;
        for (int i = 1; i < count; ++i) {
            const double w = static_cast<double>(stats.at<int>(i, cv::CC_STAT_WIDTH));
            const double h = static_cast<double>(stats.at<int>(i, cv::CC_STAT_HEIGHT));
            const double area = static_cast<double>(stats.at<int>(i, cv::CC_STAT_AREA));
            totalArea += area;
            const double thick = horizontal ? h : w;
            const double span = horizontal ? w : h;
            if (thick >= charSize * 0.4 && thick <= charSize * 1.85
                && span >= std::max(thick * 1.8, charSize * 2.1)) {
                goodArea += area;
            }
        }
        return (totalArea > 0.0) ? (goodArea / totalArea) : 0.0;
    };
    return clampD(evalAxis(true) - evalAxis(false), -1.0, 1.0);
}

void splitThickBand(
    const Band& band,
    const std::vector<double>& profile,
    double lineThick,
    int depth,
    std::vector<Band>& out)
{
    const int width = band.u1 - band.u0 + 1;
    if (depth >= 7 || static_cast<double>(width) <= lineThick * 1.68) {
        out.push_back(band);
        return;
    }

    const int margin = std::max(3, static_cast<int>(std::lround(lineThick * 0.4)));
    const int lo = band.u0 + margin;
    const int hi = band.u1 - margin;
    if (lo >= hi) {
        out.push_back(band);
        return;
    }

    int bestU = -1;
    double bestRatio = std::numeric_limits<double>::infinity();
    for (int u = lo; u <= hi; ++u) {
        double leftPeak = 0.0;
        for (int k = band.u0; k < u; ++k) leftPeak = std::max(leftPeak, profile[static_cast<std::size_t>(k)]);
        double rightPeak = 0.0;
        for (int k = u + 1; k <= band.u1; ++k) rightPeak = std::max(rightPeak, profile[static_cast<std::size_t>(k)]);
        const double refPeak = std::min(leftPeak, rightPeak);
        if (refPeak <= 0.0) continue;
        const double ratio = profile[static_cast<std::size_t>(u)] / refPeak;
        if (ratio < bestRatio) {
            bestRatio = ratio;
            bestU = u;
        }
    }

    const double maxValleyRatio = (static_cast<double>(width) > lineThick * 2.4) ? 0.48 : 0.34;
    if (bestU < 0 || bestRatio > maxValleyRatio) {
        out.push_back(band);
        return;
    }

    int leftEnd = bestU - 1;
    while (leftEnd > band.u0 && profile[static_cast<std::size_t>(leftEnd)] <= profile[static_cast<std::size_t>(bestU)] * 1.15) {
        --leftEnd;
    }
    int rightStart = bestU + 1;
    while (rightStart < band.u1 && profile[static_cast<std::size_t>(rightStart)] <= profile[static_cast<std::size_t>(bestU)] * 1.15) {
        ++rightStart;
    }

    if (static_cast<double>(leftEnd - band.u0 + 1) < lineThick * 0.3
        || static_cast<double>(band.u1 - rightStart + 1) < lineThick * 0.3) {
        out.push_back(band);
        return;
    }

    splitThickBand({band.u0, leftEnd}, profile, lineThick, depth + 1, out);
    splitThickBand({rightStart, band.u1}, profile, lineThick, depth + 1, out);
}

std::optional<IntRect> tightenBoxInSlantedBand(
    const std::uint8_t* inkData,
    int width,
    int height,
    const IntRect& region,
    const Band& band,
    bool horizontal,
    int offset,
    double vMid,
    double tanA,
    double charSize)
{
    const int vMin = horizontal ? region.x0 : region.y0;
    const int vMax = horizontal ? region.x1 : region.y1;
    const int spanLen = vMax - vMin + 1;
    std::vector<std::uint32_t> spanProf(static_cast<std::size_t>(spanLen), 0);
    int totalInk = 0;

    const double uBandLo = static_cast<double>(band.u0 + offset);
    const double uBandHi = static_cast<double>(band.u1 + offset);

    for (int y = region.y0; y <= region.y1; ++y) {
        const int rowOff = y * width;
        for (int x = region.x0; x <= region.x1; ++x) {
            if (inkData[rowOff + x] == 0) continue;
            const double u = static_cast<double>(horizontal ? y : x);
            const int v = horizontal ? x : y;
            const double uSlant = u - (static_cast<double>(v) - vMid) * tanA;
            if (uSlant >= uBandLo - 0.5 && uSlant <= uBandHi + 0.5) {
                ++spanProf[static_cast<std::size_t>(v - vMin)];
                ++totalInk;
            }
        }
    }

    const int minBandInk = std::max(12, static_cast<int>(std::lround(charSize * 0.65)));
    if (totalInk < minBandInk) {
        return std::nullopt;
    }

    const int bridge = std::max(2, static_cast<int>(std::lround(charSize * 0.35)));
    const int minSegInk = std::max(6, static_cast<int>(std::lround(charSize * 0.3)));
    struct SpanSeg {
        int v0, v1, ink;
    };
    std::vector<SpanSeg> segments;
    int segStart = -1, segEnd = -1, segInk = 0, zeroRun = 0;
    for (int i = 0; i < spanLen; ++i) {
        if (spanProf[static_cast<std::size_t>(i)] > 0) {
            if (segStart < 0) segStart = i;
            segEnd = i;
            segInk += static_cast<int>(spanProf[static_cast<std::size_t>(i)]);
            zeroRun = 0;
        } else if (segStart >= 0) {
            ++zeroRun;
            if (zeroRun > bridge) {
                segments.push_back({segStart + vMin, segEnd + vMin, segInk});
                segStart = -1;
                segEnd = -1;
                segInk = 0;
                zeroRun = 0;
            }
        }
    }
    if (segStart >= 0) {
        segments.push_back({segStart + vMin, segEnd + vMin, segInk});
    }

    std::vector<SpanSeg> strong;
    for (const auto& s : segments) {
        if (s.ink >= minSegInk || static_cast<double>(s.v1 - s.v0 + 1) >= charSize * 0.3) {
            strong.push_back(s);
        }
    }
    const auto& kept = strong.empty() ? segments : strong;
    if (kept.empty()) {
        return std::nullopt;
    }
    const int v0 = kept.front().v0;
    const int v1 = kept.back().v1;

    int xMin = width, xMax = 0, yMin = height, yMax = 0, refinedInk = 0;
    for (int y = region.y0; y <= region.y1; ++y) {
        if (!horizontal && (y < v0 || y > v1)) continue;
        const int rowOff = y * width;
        for (int x = region.x0; x <= region.x1; ++x) {
            if (horizontal && (x < v0 || x > v1)) continue;
            if (inkData[rowOff + x] == 0) continue;
            const double u = static_cast<double>(horizontal ? y : x);
            const double v = static_cast<double>(horizontal ? x : y);
            const double uSlant = u - (v - vMid) * tanA;
            if (uSlant >= uBandLo - 0.5 && uSlant <= uBandHi + 0.5) {
                xMin = std::min(xMin, x);
                xMax = std::max(xMax, x);
                yMin = std::min(yMin, y);
                yMax = std::max(yMax, y);
                ++refinedInk;
            }
        }
    }

    if (refinedInk < minBandInk || xMin > xMax || yMin > yMax) {
        return std::nullopt;
    }
    const int bw = xMax - xMin + 1;
    const int bh = yMax - yMin + 1;
    if (static_cast<double>(std::max(bw, bh)) < std::max(6.0, charSize * 0.45)) return std::nullopt;
    if (static_cast<double>(std::min(bw, bh)) < std::max(3.0, charSize * 0.16)) return std::nullopt;
    if (static_cast<double>(refinedInk) / static_cast<double>(std::max(1, std::max(bw, bh))) < 1.3
        && static_cast<double>(std::min(bw, bh)) < charSize * 0.42) {
        return std::nullopt;
    }
    return IntRect{xMin, yMin, xMax, yMax};
}

std::vector<IntRect> extractLineBoxesInRegion(
    const std::uint8_t* inkData,
    int width,
    int height,
    const IntRect& region,
    bool horizontal,
    double charSize,
    const std::vector<LineSegment>& barriers)
{
    const double angle = bestSlantedProfileScore(inkData, width, region, horizontal, charSize).second;
    SlantedProfile sp = buildSlantedProfile(inkData, width, region, horizontal, angle);
    const int primaryLen = static_cast<int>(sp.profile.size());

    std::vector<int> barrierPositions;
    for (const auto& seg : barriers) {
        const bool inside = horizontal
            ? (seg.cy >= region.y0 && seg.cy <= region.y1 && seg.x1 >= region.x0 && seg.x0 <= region.x1)
            : (seg.cx >= region.x0 && seg.cx <= region.x1 && seg.y1 >= region.y0 && seg.y0 <= region.y1);
        if (!inside) continue;
        const double u = horizontal ? seg.cy : seg.cx;
        const double v = horizontal ? seg.cx : seg.cy;
        const int idx = static_cast<int>(std::lround(u - (v - sp.vMid) * sp.tanA)) - sp.offset;
        if (idx > 2 && idx < primaryLen - 3) {
            barrierPositions.push_back(idx);
        }
    }
    const auto mergedBarriers = mergeClosePositions(std::move(barrierPositions), std::max(4, static_cast<int>(std::lround(charSize * 0.3))));

    std::unordered_set<int> barrierSet;
    for (int pos : mergedBarriers) {
        for (int d = -1; d <= 1; ++d) {
            const int p = pos + d;
            if (p >= 0 && p < primaryLen) {
                sp.profile[static_cast<std::size_t>(p)] = 0.0;
                barrierSet.insert(p);
            }
        }
    }

    const int smoothRadius = (charSize < 22.0) ? 1 : std::max(1, static_cast<int>(std::lround(charSize * 0.045)));
    std::vector<double> profile = smooth1D(sp.profile, smoothRadius);
    for (int p : barrierSet) profile[static_cast<std::size_t>(p)] = 0.0;

    std::vector<double> posVals;
    for (double v : profile) {
        if (v > 0.0) posVals.push_back(v);
    }
    if (posVals.empty()) {
        return {};
    }

    const double p85 = quantileOf(std::move(posVals), 0.85, 1.0);
    const double valleyThresh = std::max(0.5, p85 * 0.06);

    std::vector<Band> initialBands;
    int start = -1;
    for (int u = 0; u < primaryLen; ++u) {
        if (profile[static_cast<std::size_t>(u)] > valleyThresh) {
            if (start < 0) start = u;
        } else if (start >= 0) {
            initialBands.push_back({start, u - 1});
            start = -1;
        }
    }
    if (start >= 0) {
        initialBands.push_back({start, primaryLen - 1});
    }

    std::vector<Band> filtered;
    for (const auto& b : initialBands) {
        double ink = 0.0;
        for (int u = b.u0; u <= b.u1; ++u) ink += sp.profile[static_cast<std::size_t>(u)];
        if (static_cast<double>(b.u1 - b.u0 + 1) >= std::max(3.0, charSize * 0.14)
            || ink >= std::max(12.0, charSize * 0.7)) {
            filtered.push_back(b);
        }
    }
    if (filtered.empty()) {
        return {};
    }

    std::vector<double> normalWidths;
    std::vector<double> allWidths;
    for (const auto& b : filtered) {
        const double t = static_cast<double>(b.u1 - b.u0 + 1);
        allWidths.push_back(t);
        if (t >= charSize * 0.45 && t <= charSize * 2.2) normalWidths.push_back(t);
    }
    const double medThick = quantileOf(normalWidths.empty() ? std::move(allWidths) : std::move(normalWidths), 0.5, charSize);
    const double lineThick = clampD(medThick, charSize * 0.65, charSize * 1.65);

    const auto hasBarrierBetween = [&mergedBarriers](int aEnd, int bStart) {
        for (int pos : mergedBarriers) {
            if (pos > aEnd && pos < bStart) return true;
        }
        return false;
    };

    std::vector<Band> merged;
    for (const auto& band : filtered) {
        if (!merged.empty() && !hasBarrierBetween(merged.back().u1, band.u0)) {
            auto& prev = merged.back();
            const double gap = static_cast<double>(band.u0 - prev.u1 - 1);
            const double combined = static_cast<double>(band.u1 - prev.u0 + 1);
            const double prevT = static_cast<double>(prev.u1 - prev.u0 + 1);
            const double curT = static_cast<double>(band.u1 - band.u0 + 1);
            const bool eitherThin = std::min(prevT, curT) <= lineThick * 0.45;
            if ((gap <= std::max(3.0, lineThick * 0.28) && combined <= lineThick * 1.38)
                || (eitherThin && gap <= std::max(4.0, lineThick * 0.35) && combined <= lineThick * 1.52)) {
                prev.u1 = band.u1;
                continue;
            }
        }
        merged.push_back(band);
    }

    std::vector<IntRect> rects;
    for (const auto& band : merged) {
        std::vector<Band> pieces;
        splitThickBand(band, profile, lineThick, 0, pieces);
        for (const auto& piece : pieces) {
            if (const auto box = tightenBoxInSlantedBand(
                    inkData, width, height, region, piece, horizontal, sp.offset, sp.vMid, sp.tanA, charSize)) {
                rects.push_back(*box);
            }
        }
    }
    return rects;
}

std::vector<IntRect> extractLineBoxes(
    const std::uint8_t* inkData,
    int width,
    int height,
    const IntRect& region,
    bool horizontal,
    double charSize,
    const std::vector<LineSegment>& barriers)
{
    const int rw = region.x1 - region.x0 + 1;
    std::vector<IntRect> rects;

    if (!horizontal && static_cast<double>(rw) > charSize * 9.0) {
        const int midLo = static_cast<int>(std::lround(region.x0 + rw * 0.38));
        const int midHi = static_cast<int>(std::lround(region.x0 + rw * 0.62));
        std::vector<double> colProf(static_cast<std::size_t>(rw), 0.0);
        for (int y = region.y0; y <= region.y1; ++y) {
            const int rowOff = y * width;
            for (int x = region.x0; x <= region.x1; ++x) {
                if (inkData[rowOff + x] > 0) {
                    colProf[static_cast<std::size_t>(x - region.x0)] += 1.0;
                }
            }
        }
        const auto smCol = smooth1D(colProf, std::max(2, static_cast<int>(std::lround(charSize * 0.15))));
        int splitX = (region.x0 + region.x1) / 2;
        double minVal = std::numeric_limits<double>::infinity();
        for (int x = midLo; x <= midHi; ++x) {
            const double v = smCol[static_cast<std::size_t>(x - region.x0)];
            if (v < minVal) {
                minVal = v;
                splitX = x;
            }
        }
        const IntRect leftR{region.x0, region.y0, splitX, region.y1};
        const IntRect rightR{splitX + 1, region.y0, region.x1, region.y1};
        const auto lBest = bestSlantedProfileScore(inkData, width, leftR, false, charSize);
        const auto rBest = bestSlantedProfileScore(inkData, width, rightR, false, charSize);
        const auto fullBest = bestSlantedProfileScore(inkData, width, region, false, charSize);
        if (std::abs(lBest.second - rBest.second) >= 2.0
            || (lBest.first + rBest.first) * 0.5 > fullBest.first + 0.04) {
            auto leftBoxes = extractLineBoxesInRegion(inkData, width, height, leftR, horizontal, charSize, barriers);
            auto rightBoxes = extractLineBoxesInRegion(inkData, width, height, rightR, horizontal, charSize, barriers);
            rects = std::move(leftBoxes);
            rects.insert(rects.end(), rightBoxes.begin(), rightBoxes.end());
        }
    }

    if (rects.empty()) {
        rects = extractLineBoxesInRegion(inkData, width, height, region, horizontal, charSize, barriers);
    }
    if (rects.empty()) {
        return {};
    }

    if (rects.size() >= 4) {
        std::vector<double> thicks;
        std::vector<double> spans;
        for (const auto& r : rects) {
            thicks.push_back(static_cast<double>(horizontal ? (r.y1 - r.y0 + 1) : (r.x1 - r.x0 + 1)));
            spans.push_back(static_cast<double>(horizontal ? (r.x1 - r.x0 + 1) : (r.y1 - r.y0 + 1)));
        }
        const double medT = quantileOf(std::move(thicks), 0.5, charSize);
        const double medS = quantileOf(std::move(spans), 0.5, charSize * 3.0);
        std::vector<IntRect> cleaned;
        for (const auto& r : rects) {
            const double t = static_cast<double>(horizontal ? (r.y1 - r.y0 + 1) : (r.x1 - r.x0 + 1));
            const double s = static_cast<double>(horizontal ? (r.x1 - r.x0 + 1) : (r.y1 - r.y0 + 1));
            if (!(t < medT * 0.38 && s < medS * 0.28)) {
                cleaned.push_back(r);
            }
        }
        if (!cleaned.empty()) {
            rects = std::move(cleaned);
        }
    }

    const int padPrimary = std::max(2, static_cast<int>(std::lround(charSize * 0.07)));
    const int padSpan = std::max(2, static_cast<int>(std::lround(charSize * 0.09)));
    std::sort(rects.begin(), rects.end(), [horizontal](const IntRect& a, const IntRect& b) {
        return horizontal ? ((a.y0 + a.y1) < (b.y0 + b.y1)) : ((a.x0 + a.x1) < (b.x0 + b.x1));
    });

    std::vector<IntRect> padded;
    padded.reserve(rects.size());
    for (std::size_t i = 0; i < rects.size(); ++i) {
        const auto& r = rects[i];
        const IntRect* prev = (i > 0) ? &rects[i - 1] : nullptr;
        const IntRect* next = (i + 1 < rects.size()) ? &rects[i + 1] : nullptr;
        if (horizontal) {
            const int maxTopPad = prev ? std::max(0, (r.y0 - prev->y1 - 1) / 2) : padPrimary;
            const int maxBotPad = next ? std::max(0, (next->y0 - r.y1 - 1) / 2) : padPrimary;
            padded.push_back({
                std::max(0, r.x0 - padSpan),
                std::max(0, r.y0 - std::min(padPrimary, maxTopPad)),
                std::min(width - 1, r.x1 + padSpan),
                std::min(height - 1, r.y1 + std::min(padPrimary, maxBotPad))
            });
        } else {
            const int maxLeftPad = prev ? std::max(0, (r.x0 - prev->x1 - 1) / 2) : padPrimary;
            const int maxRightPad = next ? std::max(0, (next->x0 - r.x1 - 1) / 2) : padPrimary;
            padded.push_back({
                std::max(0, r.x0 - std::min(padPrimary, maxLeftPad)),
                std::max(0, r.y0 - padSpan),
                std::min(width - 1, r.x1 + std::min(padPrimary, maxRightPad)),
                std::min(height - 1, r.y1 + padSpan)
            });
        }
    }
    return padded;
}

} // namespace

BookTextLayoutResult detectBookTextLayoutClassical(const std::uint8_t* grayBuf, int width, int height)
{
    BookTextLayoutResult result;
    result.engine = QStringLiteral("cv");
    if (!grayBuf || width < 16 || height < 16) {
        return result;
    }

    const int minDim = std::min(width, height);
    const cv::Mat contGray(height, width, CV_8UC1, const_cast<std::uint8_t*>(grayBuf));
    const std::uint8_t* gray = grayBuf;

    // 1. 极性检测（兼容黑字白纸与白字黑底碑帖）
    std::array<std::uint32_t, 256> centerHist{};
    std::uint64_t centerCount = 0;
    const int cx0 = static_cast<int>(std::floor(width * 0.15));
    const int cx1 = static_cast<int>(std::ceil(width * 0.85));
    const int cy0 = static_cast<int>(std::floor(height * 0.15));
    const int cy1 = static_cast<int>(std::ceil(height * 0.85));
    for (int y = cy0; y < cy1; ++y) {
        const int rowOff = y * width;
        for (int x = cx0; x < cx1; ++x) {
            ++centerHist[gray[rowOff + x]];
            ++centerCount;
        }
    }
    const auto histQuantile = [&](double q) -> int {
        const double target = static_cast<double>(centerCount) * q;
        double acc = 0.0;
        for (int v = 0; v < 256; ++v) {
            acc += static_cast<double>(centerHist[static_cast<std::size_t>(v)]);
            if (acc >= target) return v;
        }
        return 128;
    };
    const int p50 = histQuantile(0.5);
    const int p92 = histQuantile(0.92);
    const bool inverted = (p50 < 95 && p92 - p50 > 40);

    cv::Mat src;
    if (inverted) {
        cv::bitwise_not(contGray, src);
    } else {
        src = contGray;
    }

    const int closeSize = std::min(27, std::max(13, 2 * static_cast<int>(std::lround(minDim * 0.011)) + 1));
    const cv::Mat closeKernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(closeSize, closeSize));
    cv::Mat bg;
    cv::morphologyEx(src, bg, cv::MORPH_CLOSE, closeKernel);

    const std::uint8_t* srcData = src.ptr<std::uint8_t>();
    const std::uint8_t* bgData = bg.ptr<std::uint8_t>();

    std::vector<double> bgCenterSamples;
    const int stepBg = std::max(1, static_cast<int>(std::floor(std::sqrt(static_cast<double>(centerCount) / 4000.0))));
    for (int y = cy0; y < cy1; y += stepBg) {
        for (int x = cx0; x < cx1; x += stepBg) {
            bgCenterSamples.push_back(static_cast<double>(bgData[y * width + x]));
        }
    }
    const double paperRef = quantileOf(std::move(bgCenterSamples), 0.75, 200.0);
    const int minPaperBg = (paperRef > 130.0) ? std::max(65, static_cast<int>(std::lround(paperRef * 0.48))) : 28;

    const int totalPx = width * height;
    std::vector<std::uint8_t> diffBuf(static_cast<std::size_t>(totalPx), 0);
    std::array<std::uint32_t, 256> diffHist{};
    std::uint64_t diffTotal = 0;
    for (int i = 0; i < totalPx; ++i) {
        if (static_cast<int>(bgData[i]) < minPaperBg) continue;
        const int d = static_cast<int>(bgData[i]) - static_cast<int>(srcData[i]);
        if (d > 0) {
            diffBuf[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(d);
            ++diffHist[static_cast<std::size_t>(d)];
            ++diffTotal;
        }
    }

    const int otsu = otsuFromHistogram(diffHist, diffTotal, 6);
    const int inkThresh = clampI(static_cast<int>(std::lround(otsu * 0.72)), 18, 72);

    cv::Mat inkMask(height, width, CV_8UC1);
    std::uint8_t* inkData = inkMask.ptr<std::uint8_t>();
    int rawInkCount = 0;
    for (int i = 0; i < totalPx; ++i) {
        if (static_cast<int>(diffBuf[static_cast<std::size_t>(i)]) >= inkThresh) {
            inkData[i] = 255;
            ++rawInkCount;
        } else {
            inkData[i] = 0;
        }
    }
    if (rawInkCount < 30 || static_cast<double>(rawInkCount) > static_cast<double>(totalPx) * 0.65) {
        return result;
    }

    // 3. 多角度栏线检测与去除
    const int hLineLen = std::max(55, static_cast<int>(std::lround(width * 0.13)));
    const int vLineLen = std::max(55, static_cast<int>(std::lround(height * 0.13)));
    const int maxLineThickH = std::max(10, static_cast<int>(std::lround(height * 0.016)));
    const int maxLineThickV = std::max(10, static_cast<int>(std::lround(width * 0.016)));

    cv::Mat sensitiveMask(height, width, CV_8UC1);
    const int sensThresh = std::max(14, std::min(22, static_cast<int>(std::lround(inkThresh * 0.55))));
    std::uint8_t* sensData = sensitiveMask.ptr<std::uint8_t>();
    for (int i = 0; i < totalPx; ++i) {
        sensData[i] = (static_cast<int>(diffBuf[static_cast<std::size_t>(i)]) >= sensThresh) ? 255 : 0;
    }

    const auto [hLineMask, hSegments] = detectMultiAngleLines(inkMask, false, hLineLen, maxLineThickH, {-8, -4, 0, 4, 8});
    const auto [vLineMask, vSegments] = detectMultiAngleLines(sensitiveMask, true, vLineLen, std::min(8, maxLineThickV), {-6, -3, 0, 3, 6});

    cv::Mat textInk(height, width, CV_8UC1);
    const std::uint8_t* hLineData = hLineMask.ptr<std::uint8_t>();
    const std::uint8_t* vLineData = vLineMask.ptr<std::uint8_t>();
    std::uint8_t* cleanTextData = textInk.ptr<std::uint8_t>();
    for (int i = 0; i < totalPx; ++i) {
        cleanTextData[i] = (inkData[i] > 0 && hLineData[i] == 0 && vLineData[i] == 0) ? 255 : 0;
    }

    // 4. 连通域去噪
    cv::Mat labels, stats, centroids;
    const int ccCount = cv::connectedComponentsWithStats(textInk, labels, stats, centroids);
    const double scaleRatio = static_cast<double>(minDim) / 500.0;
    const int minNoiseArea = std::max(4, static_cast<int>(std::lround(scaleRatio * scaleRatio * 4.0)));

    std::vector<CvComponent> rawValidComps;
    for (int i = 1; i < ccCount; ++i) {
        const int x = stats.at<int>(i, cv::CC_STAT_LEFT);
        const int y = stats.at<int>(i, cv::CC_STAT_TOP);
        const int w = stats.at<int>(i, cv::CC_STAT_WIDTH);
        const int h = stats.at<int>(i, cv::CC_STAT_HEIGHT);
        const int area = stats.at<int>(i, cv::CC_STAT_AREA);
        if (area < minNoiseArea) continue;
        if (static_cast<double>(w) > width * 0.45 && static_cast<double>(h) > height * 0.45) continue;

        const bool touchesEdge = (x <= 1 || y <= 1 || x + w >= width - 1 || y + h >= height - 1);
        const double fill = static_cast<double>(area) / static_cast<double>(std::max(1, w * h));
        if (touchesEdge
            && (static_cast<double>(area) > static_cast<double>(totalPx) * 0.012
                || static_cast<double>(w) > width * 0.32
                || static_cast<double>(h) > height * 0.32
                || (fill > 0.6 && static_cast<double>(std::max(w, h)) > minDim * 0.1))) {
            continue;
        }
        if (static_cast<double>(w) > width * 0.18
            && static_cast<double>(area) / static_cast<double>(w) <= static_cast<double>(maxLineThickH) * 1.2
            && static_cast<double>(h) <= height * 0.08) {
            continue;
        }
        if (static_cast<double>(h) > height * 0.18
            && static_cast<double>(area) / static_cast<double>(h) <= static_cast<double>(maxLineThickV) * 1.2
            && static_cast<double>(w) <= width * 0.08) {
            continue;
        }
        rawValidComps.push_back({i, x, y, w, h, area});
    }
    if (rawValidComps.size() < 2) {
        return result;
    }

    std::unordered_set<int> tempIds;
    for (const auto& c : rawValidComps) tempIds.insert(c.id);
    for (int y = 0; y < height; ++y) {
        const int* lblRow = labels.ptr<int>(y);
        std::uint8_t* dstRow = textInk.ptr<std::uint8_t>(y);
        for (int x = 0; x < width; ++x) {
            dstRow[x] = (tempIds.count(lblRow[x]) > 0) ? 255 : 0;
        }
    }

    const auto validComps = isolateMainDocumentRegion(textInk, rawValidComps);
    std::unordered_set<int> validIds;
    for (const auto& c : validComps) validIds.insert(c.id);

    int tx0 = width, ty0 = height, tx1 = 0, ty1 = 0;
    for (int y = 0; y < height; ++y) {
        const int* lblRow = labels.ptr<int>(y);
        std::uint8_t* dstRow = textInk.ptr<std::uint8_t>(y);
        for (int x = 0; x < width; ++x) {
            if (validIds.count(lblRow[x]) > 0) {
                dstRow[x] = 255;
                tx0 = std::min(tx0, x);
                tx1 = std::max(tx1, x);
                ty0 = std::min(ty0, y);
                ty1 = std::max(ty1, y);
            } else {
                dstRow[x] = 0;
            }
        }
    }
    if (tx0 >= tx1 || ty0 >= ty1) {
        return result;
    }
    const IntRect textRegion{tx0, ty0, tx1, ty1};

    // 5. 面积加权字符尺寸估计
    struct SizeItem {
        double d;
        int area;
    };
    std::vector<SizeItem> sizeItems;
    int totalSizeArea = 0;
    for (const auto& c : validComps) {
        const double d = static_cast<double>(std::max(c.w, c.h));
        if (d >= 4.0 && d <= static_cast<double>(minDim) * 0.22) {
            sizeItems.push_back({d, c.area});
            totalSizeArea += c.area;
        }
    }
    std::sort(sizeItems.begin(), sizeItems.end(), [](const SizeItem& a, const SizeItem& b) {
        return a.d < b.d;
    });
    double weightedMed = 24.0;
    if (totalSizeArea > 0) {
        double acc = 0.0;
        const double target = static_cast<double>(totalSizeArea) * 0.55;
        for (const auto& item : sizeItems) {
            acc += static_cast<double>(item.area);
            if (acc >= target) {
                weightedMed = item.d;
                break;
            }
        }
    }
    const double charSize = clampD(weightedMed, 8.0, static_cast<double>(minDim) * 0.16);
    const auto charBoxes = mergeIntoCharBoxes(validComps, charSize);

    const double tw = static_cast<double>(tx1 - tx0 + 1);
    const double th = static_cast<double>(ty1 - ty0 + 1);
    const double minRulingLen = charSize * 2.6;
    const double edgeMarginY = std::max(charSize * 1.2, th * 0.14);
    const double edgeMarginX = std::max(charSize * 1.2, tw * 0.14);

    std::vector<int> intHPos;
    for (const auto& s : hSegments) {
        if (static_cast<double>(s.length) >= minRulingLen
            && s.cy > ty0 + edgeMarginY && s.cy < ty1 - edgeMarginY
            && s.x1 > tx0 && s.x0 < tx1) {
            intHPos.push_back(static_cast<int>(std::lround(s.cy)));
        }
    }
    std::vector<int> intVPos;
    for (const auto& s : vSegments) {
        if (static_cast<double>(s.length) >= minRulingLen
            && s.cx > tx0 + edgeMarginX && s.cx < tx1 - edgeMarginX
            && s.y1 > ty0 && s.y0 < ty1) {
            intVPos.push_back(static_cast<int>(std::lround(s.cx)));
        }
    }
    const int mergeTol = std::max(8, static_cast<int>(std::lround(charSize * 0.9)));
    const int distinctHCount = static_cast<int>(mergeClosePositions(std::move(intHPos), mergeTol).size());
    const int distinctVCount = static_cast<int>(mergeClosePositions(std::move(intVPos), mergeTol).size());

    // 6. 多线索融合方向判别
    const double nnScore = computeNeighborDirectionScore(charBoxes, charSize);
    const double projScore = computeProjectionDirectionScore(cleanTextData, width, textRegion, charSize);
    const double morphScore = computeMorphDirectionScore(textInk, charSize);
    const double textScore = 0.36 * nnScore + 0.38 * projScore + 0.26 * morphScore;

    double rulingScore = 0.0;
    if (distinctVCount >= 2 && static_cast<double>(distinctVCount) > static_cast<double>(distinctHCount) * 1.5) {
        rulingScore = -std::min(1.0, static_cast<double>(distinctVCount) / 5.0);
    } else if (distinctHCount >= 2 && static_cast<double>(distinctHCount) > static_cast<double>(distinctVCount) * 1.5) {
        rulingScore = std::min(1.0, static_cast<double>(distinctHCount) / 5.0);
    }

    const bool textUnanimousH = (nnScore > 0.05 && projScore > 0.05 && morphScore > 0.05);
    const bool textUnanimousV = (nnScore < -0.05 && projScore < -0.05 && morphScore < -0.05);
    const double effectiveRuling =
        ((textUnanimousV && rulingScore > 0.0 && distinctHCount < 5)
         || (textUnanimousH && rulingScore < 0.0 && distinctVCount < 5))
        ? 0.0
        : rulingScore;

    const double totalScore = (effectiveRuling != 0.0) ? (0.8 * textScore + 0.2 * effectiveRuling) : textScore;
    const BookTextDirection direction = (totalScore >= 0.0) ? BookTextDirection::Horizontal : BookTextDirection::Vertical;
    const double confidence = clampD(std::abs(totalScore), 0.0, 1.0);
    const bool horizontal = (direction == BookTextDirection::Horizontal);

    // 7. 按判定方向提取每整行或每整列矩形框
    std::vector<LineSegment> barrierSegments;
    if (horizontal) {
        for (const auto& s : hSegments) {
            if (static_cast<double>(s.length) >= minRulingLen
                && s.cy > ty0 + charSize * 0.6 && s.cy < ty1 - charSize * 0.6
                && s.x1 > tx0 && s.x0 < tx1) {
                barrierSegments.push_back(s);
            }
        }
    } else {
        for (const auto& s : vSegments) {
            if (static_cast<double>(s.length) >= minRulingLen
                && s.cx > tx0 + charSize * 0.6 && s.cx < tx1 - charSize * 0.6
                && s.y1 > ty0 && s.y0 < ty1) {
                barrierSegments.push_back(s);
            }
        }
    }

    auto pixelBoxes = extractLineBoxes(cleanTextData, width, height, textRegion, horizontal, charSize, barrierSegments);
    if (pixelBoxes.empty()) {
        return result;
    }

    std::sort(pixelBoxes.begin(), pixelBoxes.end(), [horizontal](const IntRect& a, const IntRect& b) {
        return horizontal
            ? ((a.y0 + a.y1) * 0.5 < (b.y0 + b.y1) * 0.5)
            : ((b.x0 + b.x1) * 0.5 < (a.x0 + a.x1) * 0.5);
    });

    result.direction = direction;
    result.confidence = confidence;
    result.boxes.reserve(pixelBoxes.size());
    const double invW = 1.0 / static_cast<double>(width);
    const double invH = 1.0 / static_cast<double>(height);
    for (std::size_t idx = 0; idx < pixelBoxes.size(); ++idx) {
        const auto& r = pixelBoxes[idx];
        result.boxes.push_back({
            QRectF(
                clampD(static_cast<double>(r.x0) * invW, 0.0, 1.0),
                clampD(static_cast<double>(r.y0) * invH, 0.0, 1.0),
                clampD(static_cast<double>(r.x1 - r.x0 + 1) * invW, 0.0, 1.0),
                clampD(static_cast<double>(r.y1 - r.y0 + 1) * invH, 0.0, 1.0)),
            static_cast<int>(idx) + 1
        });
    }
    return result;
}

BookTextLayoutResult detectBookTextLayout(
    const core::PaintDevice& srcDevice,
    const QSize& srcSize,
    const QString& detModelPath,
    bool allowOnnx,
    const std::atomic<bool>* cancelFlag)
{
    BookTextLayoutResult empty;
    if (!srcSize.isValid() || srcSize.isEmpty()) {
        return empty;
    }
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
        return empty;
    }

    if (allowOnnx) {
        if (auto onnxRes = detectTextLayoutWithOnnx(srcDevice, srcSize, detModelPath)) {
            return *onnxRes;
        }
    }

    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
        return empty;
    }

    const cv::Mat rgb1600 = book_algo::readDeviceAsRgb8(srcDevice, srcSize, 1600, 255);
    if (rgb1600.empty()) {
        return empty;
    }
    cv::Mat gray1600;
    cv::cvtColor(rgb1600, gray1600, cv::COLOR_RGB2GRAY);
    const cv::Mat cont = gray1600.isContinuous() ? gray1600 : gray1600.clone();
    return detectBookTextLayoutClassical(cont.ptr<std::uint8_t>(), cont.cols, cont.rows);
}

} // namespace yh::algo
