#include "algo/book/BookFlattenerMath.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <thread>
#include <unordered_map>

namespace yh::algo::flattener {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSqrt2 = 1.41421356237309504880;

constexpr double kSplitDominance = 0.85;
constexpr double kSplitMinArea = 0.01;
constexpr double kSplitMinInside = 0.5;
constexpr double kSplitMinPrecision = 0.5;

constexpr double kSharpenSigma = 1.5;
constexpr double kSharpenThreshold = 2.0;

inline double clampVal(double v, double lo, double hi) noexcept
{
    return std::max(lo, std::min(hi, v));
}

inline double meanVec(const std::vector<double>& a) noexcept
{
    if (a.empty()) {
        return 0.0;
    }
    double sum = 0.0;
    for (double v : a) {
        sum += v;
    }
    return sum / static_cast<double>(a.size());
}

inline double medianVec(std::vector<double> a)
{
    if (a.empty()) {
        return 0.0;
    }
    const std::size_t mid = (a.size() - 1U) / 2U;
    std::nth_element(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(mid), a.end());
    return a[mid];
}

inline double jsRound(double x) noexcept
{
    return std::floor(x + 0.5);
}

inline std::uint8_t clampU8(double x) noexcept
{
    if (!std::isfinite(x) || x <= 0.0) {
        return 0;
    }
    if (x >= 255.0) {
        return 255;
    }
    return static_cast<std::uint8_t>(x);
}

template <typename T>
inline double bilinearSample(
    const T* data,
    int width,
    int height,
    double x,
    double y,
    int channels = 1,
    int channel = 0) noexcept
{
    const double cx = clampVal(x, 0.0, static_cast<double>(width - 1));
    const double cy = clampVal(y, 0.0, static_cast<double>(height - 1));
    const int x0 = static_cast<int>(std::floor(cx));
    const int y0 = static_cast<int>(std::floor(cy));
    const int x1 = std::min(x0 + 1, width - 1);
    const int y1 = std::min(y0 + 1, height - 1);
    const double dx = cx - static_cast<double>(x0);
    const double dy = cy - static_cast<double>(y0);

    const std::size_t r0 = static_cast<std::size_t>(y0) * static_cast<std::size_t>(width);
    const std::size_t r1 = static_cast<std::size_t>(y1) * static_cast<std::size_t>(width);
    const std::size_t ch = static_cast<std::size_t>(channels);
    const std::size_t c = static_cast<std::size_t>(channel);

    const double top = static_cast<double>(data[(r0 + static_cast<std::size_t>(x0)) * ch + c]) * (1.0 - dx)
        + static_cast<double>(data[(r0 + static_cast<std::size_t>(x1)) * ch + c]) * dx;
    const double bottom = static_cast<double>(data[(r1 + static_cast<std::size_t>(x0)) * ch + c]) * (1.0 - dx)
        + static_cast<double>(data[(r1 + static_cast<std::size_t>(x1)) * ch + c]) * dx;
    return top * (1.0 - dy) + bottom * dy;
}

template <typename Fn>
void parallelForRows(int totalRows, int minRowsForParallel, Fn&& fn)
{
    const unsigned int hw = std::max(1U, std::thread::hardware_concurrency());
    if (hw <= 1 || totalRows < minRowsForParallel) {
        fn(0, totalRows);
        return;
    }
    const int workers = std::min<int>(static_cast<int>(hw), std::max(1, totalRows / 32));
    if (workers <= 1) {
        fn(0, totalRows);
        return;
    }
    std::vector<std::thread> threads;
    threads.reserve(static_cast<std::size_t>(workers));
    const int chunk = (totalRows + workers - 1) / workers;
    for (int w = 0; w < workers; ++w) {
        const int y0 = w * chunk;
        const int y1 = std::min(totalRows, y0 + chunk);
        if (y0 < y1) {
            threads.emplace_back(fn, y0, y1);
        }
    }
    for (auto& t : threads) {
        t.join();
    }
}

FlattenerBox cellsToBox(
    const std::vector<int>& cells,
    int gateH,
    int gateW,
    int imgWidth,
    int imgHeight)
{
    int l = gateW;
    int r = 0;
    int t = gateH;
    int b = 0;
    for (int idx : cells) {
        const int x = idx % gateW;
        const int y = idx / gateW;
        l = std::min(l, x);
        r = std::max(r, x + 1);
        t = std::min(t, y);
        b = std::max(b, y + 1);
    }
    const double mx = static_cast<double>(r - l) * 0.04;
    const double my = static_cast<double>(b - t) * 0.04;
    FlattenerBox box;
    box.left = static_cast<int>(std::floor((std::max(0.0, static_cast<double>(l) - mx) / gateW) * imgWidth));
    box.top = static_cast<int>(std::floor((std::max(0.0, static_cast<double>(t) - my) / gateH) * imgHeight));
    box.right = static_cast<int>(std::ceil((std::min(static_cast<double>(gateW), static_cast<double>(r) + mx) / gateW) * imgWidth));
    box.bottom = static_cast<int>(std::ceil((std::min(static_cast<double>(gateH), static_cast<double>(b) + my) / gateH) * imgHeight));
    return box;
}

bool insidePolygon(const std::vector<Point2D>& poly, double x, double y) noexcept
{
    bool inside = false;
    const std::size_t n = poly.size();
    for (std::size_t i = 0, j = n - 1U; i < n; j = i++) {
        const double xi = poly[i].x;
        const double yi = poly[i].y;
        const double xj = poly[j].x;
        const double yj = poly[j].y;
        if ((yi > y) != (yj > y) && x < ((xj - xi) * (y - yi)) / (yj - yi) + xi) {
            inside = !inside;
        }
    }
    return inside;
}

std::vector<double> solveLinearSystem(std::vector<std::vector<double>> a, const std::vector<double>& b)
{
    const std::size_t n = b.size();
    for (std::size_t i = 0; i < n; ++i) {
        a[i].push_back(b[i]);
    }
    for (std::size_t c = 0; c < n; ++c) {
        std::size_t p = c;
        for (std::size_t r = c + 1U; r < n; ++r) {
            if (std::abs(a[r][c]) > std::abs(a[p][c])) {
                p = r;
            }
        }
        if (std::abs(a[p][c]) < 1e-12) {
            return {};
        }
        if (p != c) {
            std::swap(a[c], a[p]);
        }
        for (std::size_t r = c + 1U; r < n; ++r) {
            const double f = a[r][c] / a[c][c];
            for (std::size_t k = c; k <= n; ++k) {
                a[r][k] -= f * a[c][k];
            }
        }
    }
    std::vector<double> x(n, 0.0);
    for (std::size_t rr = n; rr > 0; --rr) {
        const std::size_t r = rr - 1U;
        double sum = a[r][n];
        for (std::size_t k = r + 1U; k < n; ++k) {
            sum -= a[r][k] * x[k];
        }
        x[r] = sum / a[r][r];
    }
    return x;
}

std::vector<double> weightedLeastSquares(
    const std::vector<std::vector<double>>& rows,
    const std::vector<double>& y,
    const std::vector<double>& w)
{
    if (rows.empty() || rows[0].empty()) {
        return {};
    }
    const std::size_t n = rows[0].size();
    std::vector<std::vector<double>> a(n, std::vector<double>(n, 0.0));
    std::vector<double> b(n, 0.0);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const double wi = w[i];
        if (wi == 0.0) {
            continue;
        }
        const auto& row = rows[i];
        const double wy = wi * y[i];
        for (std::size_t j = 0; j < n; ++j) {
            const double wrj = wi * row[j];
            b[j] += wy * row[j];
            for (std::size_t k = 0; k < n; ++k) {
                a[j][k] += wrj * row[k];
            }
        }
    }
    return solveLinearSystem(std::move(a), b);
}

std::vector<double> tukeyWeights(const std::vector<double>& r)
{
    const double scale = 4.685 * 1.4826 * std::max(medianVec(r), 1e-9);
    std::vector<double> out(r.size(), 0.0);
    for (std::size_t i = 0; i < r.size(); ++i) {
        if (r[i] < scale) {
            const double q = r[i] / scale;
            const double t = 1.0 - q * q;
            out[i] = t * t;
        }
    }
    return out;
}

std::vector<Point2D> convexHull(std::vector<Point2D> points)
{
    if (points.size() < 2U) {
        return points;
    }
    std::sort(points.begin(), points.end(), [](const Point2D& p, const Point2D& q) {
        return (p.x != q.x) ? (p.x < q.x) : (p.y < q.y);
    });
    points.erase(
        std::unique(points.begin(), points.end(), [](const Point2D& a, const Point2D& b) {
            return a.x == b.x && a.y == b.y;
        }),
        points.end());
    if (points.size() < 2U) {
        return points;
    }

    auto cross = [](const Point2D& o, const Point2D& a, const Point2D& b) noexcept {
        return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
    };

    std::vector<Point2D> lower;
    lower.reserve(points.size());
    for (const Point2D& p : points) {
        while (lower.size() >= 2U && cross(lower[lower.size() - 2U], lower.back(), p) <= 0.0) {
            lower.pop_back();
        }
        lower.push_back(p);
    }

    std::vector<Point2D> upper;
    upper.reserve(points.size());
    for (auto it = points.rbegin(); it != points.rend(); ++it) {
        while (upper.size() >= 2U && cross(upper[upper.size() - 2U], upper.back(), *it) <= 0.0) {
            upper.pop_back();
        }
        upper.push_back(*it);
    }

    if (!lower.empty()) {
        lower.pop_back();
    }
    if (!upper.empty()) {
        upper.pop_back();
    }
    lower.insert(lower.end(), upper.begin(), upper.end());
    return lower;
}

double polygonArea(const std::vector<Point2D>& poly) noexcept
{
    if (poly.size() < 3U) {
        return 0.0;
    }
    double sum = 0.0;
    for (std::size_t i = 0, j = poly.size() - 1U; i < poly.size(); j = i++) {
        sum += poly[j].x * poly[i].y - poly[i].x * poly[j].y;
    }
    return std::abs(sum) * 0.5;
}

} // namespace

void CornerFillRestore::restore(FlattenerPixels& image) const
{
    for (const SavedPixel& sp : saved) {
        if (sp.byteOffset + 2U < image.data.size()) {
            image.data[sp.byteOffset + 0U] = sp.r;
            image.data[sp.byteOffset + 1U] = sp.g;
            image.data[sp.byteOffset + 2U] = sp.b;
        }
    }
}

FlattenerPlacement wholePlacement(int width, int height) noexcept
{
    FlattenerPlacement p;
    p.matrix = {1.0, 0.0, 0.0, 1.0};
    p.offset = {0.0, 0.0};
    p.width = static_cast<double>(width);
    p.height = static_cast<double>(height);
    return p;
}

FlattenerPlacement boxPlacement(const FlattenerBox& box, int imgWidth, int imgHeight) noexcept
{
    const double l = static_cast<double>(box.left);
    const double t = static_cast<double>(box.top);
    const double r = static_cast<double>(box.right);
    const double b = static_cast<double>(box.bottom);
    const double iw = static_cast<double>(imgWidth);
    const double ih = static_cast<double>(imgHeight);

    FlattenerPlacement p;
    p.matrix = {(r - l) / iw, 0.0, 0.0, (b - t) / ih};
    p.offset = {(l + r) / iw - 1.0, (t + b) / ih - 1.0};
    p.width = r - l;
    p.height = b - t;
    return p;
}

FlattenerPlacement turnPlacement(const FlattenerPlacement& p, int k) noexcept
{
    FlattenerPlacement res = p;
    const int turns = ((k % 4) + 4) % 4;
    for (int i = 0; i < turns; ++i) {
        const auto m = res.matrix;
        res.matrix = {m[1], -m[0], m[3], -m[2]};
        std::swap(res.width, res.height);
    }
    return res;
}

Point2D placedPoint(const FlattenerPlacement& p, double x, double y) noexcept
{
    return Point2D{
        p.matrix[0] * x + p.matrix[1] * y + p.offset[0],
        p.matrix[2] * x + p.matrix[3] * y + p.offset[1]
    };
}

std::vector<float> buildModelInput(
    const FlattenerPixels& image,
    const FlattenerPlacement& p,
    int targetH,
    int targetW)
{
    const std::size_t plane = static_cast<std::size_t>(targetW) * static_cast<std::size_t>(targetH);
    std::vector<float> out(plane * 3U, 0.0f);
    const double invW = 1.0 / static_cast<double>(targetW);
    const double invH = 1.0 / static_cast<double>(targetH);

    parallelForRows(targetH, 128, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const double ny = 2.0 * (static_cast<double>(y) + 0.5) * invH - 1.0;
            const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(targetW);
            for (int x = 0; x < targetW; ++x) {
                const double nx = 2.0 * (static_cast<double>(x) + 0.5) * invW - 1.0;
                const Point2D q = placedPoint(p, nx, ny);
                const double qxf = static_cast<double>(static_cast<float>(q.x));
                const double qyf = static_cast<double>(static_cast<float>(q.y));
                const double sx = ((qxf + 1.0) * static_cast<double>(image.width)) * 0.5 - 0.5;
                const double sy = ((qyf + 1.0) * static_cast<double>(image.height)) * 0.5 - 0.5;
                const std::size_t dst = rowOff + static_cast<std::size_t>(x);
                for (int c = 0; c < 3; ++c) {
                    out[static_cast<std::size_t>(c) * plane + dst] = static_cast<float>(
                        bilinearSample(image.data.data(), image.width, image.height, sx, sy, 4, c) / 255.0);
                }
            }
        }
    });
    return out;
}

std::vector<float> buildGateInput(const FlattenerPixels& image, int targetH, int targetW)
{
    struct Tap {
        int idx;
        double weight;
    };
    auto buildTaps = [](int input, int output) {
        const double scale = static_cast<double>(input) / static_cast<double>(output);
        const double support = std::max(scale, 1.0);
        std::vector<std::vector<Tap>> res(static_cast<std::size_t>(output));
        for (int i = 0; i < output; ++i) {
            const double center = (static_cast<double>(i) + 0.5) * scale;
            const int j0 = std::max(0, static_cast<int>(std::floor(center - support)));
            const int j1 = std::min(input, static_cast<int>(std::ceil(center + support)));
            double sum = 0.0;
            auto& list = res[static_cast<std::size_t>(i)];
            for (int j = j0; j < j1; ++j) {
                const double w = std::max(0.0, 1.0 - std::abs((static_cast<double>(j) + 0.5 - center) / support));
                if (w > 0.0) {
                    list.push_back(Tap{j, w});
                    sum += w;
                }
            }
            if (sum > 0.0) {
                for (Tap& t : list) {
                    t.weight /= sum;
                }
            }
        }
        return res;
    };

    const auto xt = buildTaps(image.width, targetW);
    const auto yt = buildTaps(image.height, targetH);

    std::vector<float> temp(static_cast<std::size_t>(image.height) * static_cast<std::size_t>(targetW) * 3U, 0.0f);
    parallelForRows(image.height, 256, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const std::size_t srcRow = static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width);
            const std::size_t tmpRow = static_cast<std::size_t>(y) * static_cast<std::size_t>(targetW);
            for (int x = 0; x < targetW; ++x) {
                double red = 0.0;
                double green = 0.0;
                double blue = 0.0;
                for (const Tap& t : xt[static_cast<std::size_t>(x)]) {
                    const std::size_t si = (srcRow + static_cast<std::size_t>(t.idx)) * 4U;
                    red += (static_cast<double>(image.data[si + 0U]) / 255.0) * t.weight;
                    green += (static_cast<double>(image.data[si + 1U]) / 255.0) * t.weight;
                    blue += (static_cast<double>(image.data[si + 2U]) / 255.0) * t.weight;
                }
                const std::size_t ti = (tmpRow + static_cast<std::size_t>(x)) * 3U;
                temp[ti + 0U] = static_cast<float>(red);
                temp[ti + 1U] = static_cast<float>(green);
                temp[ti + 2U] = static_cast<float>(blue);
            }
        }
    });

    const std::size_t plane = static_cast<std::size_t>(targetW) * static_cast<std::size_t>(targetH);
    std::vector<float> out(plane * 3U, 0.0f);
    for (int y = 0; y < targetH; ++y) {
        for (int x = 0; x < targetW; ++x) {
            double red = 0.0;
            double green = 0.0;
            double blue = 0.0;
            for (const Tap& t : yt[static_cast<std::size_t>(y)]) {
                const std::size_t ti = (static_cast<std::size_t>(t.idx) * static_cast<std::size_t>(targetW)
                                        + static_cast<std::size_t>(x))
                    * 3U;
                red += static_cast<double>(temp[ti + 0U]) * t.weight;
                green += static_cast<double>(temp[ti + 1U]) * t.weight;
                blue += static_cast<double>(temp[ti + 2U]) * t.weight;
            }
            const std::size_t oi = static_cast<std::size_t>(y) * static_cast<std::size_t>(targetW)
                + static_cast<std::size_t>(x);
            out[oi] = static_cast<float>(red);
            out[plane + oi] = static_cast<float>(green);
            out[2U * plane + oi] = static_cast<float>(blue);
        }
    }
    return out;
}

std::vector<float> buildMirroredInput(const std::vector<float>& chwData, int height, int width)
{
    std::vector<float> out(chwData.size(), 0.0f);
    const std::size_t plane = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    for (int c = 0; c < 3; ++c) {
        const std::size_t cOff = static_cast<std::size_t>(c) * plane;
        for (int y = 0; y < height; ++y) {
            const std::size_t rOff = cOff + static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
            for (int x = 0; x < width; ++x) {
                out[rOff + static_cast<std::size_t>(x)] = chwData[rOff + static_cast<std::size_t>(width - 1 - x)];
            }
        }
    }
    return out;
}

FlattenerGrid gridFromCHW(const float* data, int rows, int cols)
{
    FlattenerGrid g;
    g.rows = rows;
    g.cols = cols;
    const std::size_t n = static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols);
    g.data.resize(n * 2U);
    for (std::size_t i = 0; i < n; ++i) {
        g.data[2U * i] = static_cast<double>(data[i]);
        g.data[2U * i + 1U] = static_cast<double>(data[n + i]);
    }
    return g;
}

FlattenerGrid blendFlipGrid(const FlattenerGrid& grid, const FlattenerGrid& flipped)
{
    std::vector<double> mirror(grid.data.size(), 0.0);
    std::vector<double> gaps;
    gaps.reserve(static_cast<std::size_t>(grid.rows) * static_cast<std::size_t>(grid.cols));

    for (int y = 0; y < grid.rows; ++y) {
        for (int x = 0; x < grid.cols; ++x) {
            const std::size_t a = (static_cast<std::size_t>(y) * static_cast<std::size_t>(grid.cols)
                                   + static_cast<std::size_t>(x))
                * 2U;
            const std::size_t b = (static_cast<std::size_t>(y) * static_cast<std::size_t>(grid.cols)
                                   + static_cast<std::size_t>(grid.cols - 1 - x))
                * 2U;
            mirror[a] = -flipped.data[b];
            mirror[a + 1U] = flipped.data[b + 1U];
            gaps.push_back(std::hypot(grid.data[a] - mirror[a], grid.data[a + 1U] - mirror[a + 1U]) * 0.5);
        }
    }
    if (medianVec(std::move(gaps)) > 0.03) {
        return grid;
    }

    FlattenerGrid out;
    out.rows = grid.rows;
    out.cols = grid.cols;
    out.data.resize(grid.data.size());
    for (std::size_t i = 0; i < grid.data.size(); ++i) {
        out.data[i] = static_cast<double>(static_cast<float>((grid.data[i] + mirror[i]) * 0.5));
    }
    return out;
}

FlattenerGrid composeGrid(const FlattenerGrid& grid, const FlattenerPlacement& placement)
{
    FlattenerGrid out;
    out.rows = grid.rows;
    out.cols = grid.cols;
    out.data.resize(grid.data.size());
    for (std::size_t i = 0; i < grid.data.size(); i += 2U) {
        const Point2D q = placedPoint(placement, grid.data[i], grid.data[i + 1U]);
        out.data[i] = q.x;
        out.data[i + 1U] = q.y;
    }
    return out;
}

FlattenerGrid quarterTurnGrid(const FlattenerGrid& grid, int k)
{
    FlattenerGrid res = grid;
    const int turns = ((k % 4) + 4) % 4;
    for (int n = 0; n < turns; ++n) {
        FlattenerGrid next;
        next.rows = res.cols;
        next.cols = res.rows;
        next.data.resize(res.data.size());
        for (int r = 0; r < res.cols; ++r) {
            for (int c = 0; c < res.rows; ++c) {
                const std::size_t to = (static_cast<std::size_t>(r) * static_cast<std::size_t>(res.rows)
                                        + static_cast<std::size_t>(c))
                    * 2U;
                const std::size_t from = (static_cast<std::size_t>(c) * static_cast<std::size_t>(res.cols)
                                          + static_cast<std::size_t>(res.cols - 1 - r))
                    * 2U;
                next.data[to] = res.data[from];
                next.data[to + 1U] = res.data[from + 1U];
            }
        }
        res = std::move(next);
    }
    return res;
}

std::vector<Point2D> gridOutline(const FlattenerGrid& grid, int imgWidth, int imgHeight)
{
    std::vector<Point2D> points;
    points.reserve(static_cast<std::size_t>((grid.rows + grid.cols) * 2));
    for (int r = 0; r < grid.rows; ++r) {
        for (int c = 0; c < grid.cols; ++c) {
            if (r > 0 && r < grid.rows - 1 && c > 0 && c < grid.cols - 1) {
                continue;
            }
            const std::size_t i = (static_cast<std::size_t>(r) * static_cast<std::size_t>(grid.cols)
                                   + static_cast<std::size_t>(c))
                * 2U;
            points.push_back(Point2D{
                ((grid.data[i] + 1.0) * static_cast<double>(imgWidth)) * 0.5,
                ((grid.data[i + 1U] + 1.0) * static_cast<double>(imgHeight)) * 0.5
            });
        }
    }
    return points;
}

std::vector<Point2D> gridOutlinePolygon(const FlattenerGrid& grid, int imgWidth, int imgHeight)
{
    auto point = [&](int r, int c) -> Point2D {
        const std::size_t i = (static_cast<std::size_t>(r) * static_cast<std::size_t>(grid.cols)
                               + static_cast<std::size_t>(c))
            * 2U;
        return Point2D{
            ((grid.data[i] + 1.0) * static_cast<double>(imgWidth)) * 0.5,
            ((grid.data[i + 1U] + 1.0) * static_cast<double>(imgHeight)) * 0.5
        };
    };
    std::vector<Point2D> pts;
    pts.reserve(static_cast<std::size_t>(2 * (grid.rows + grid.cols - 2)));
    for (int c = 0; c < grid.cols; ++c) {
        pts.push_back(point(0, c));
    }
    for (int r = 1; r < grid.rows; ++r) {
        pts.push_back(point(r, grid.cols - 1));
    }
    for (int c = grid.cols - 2; c >= 0; --c) {
        pts.push_back(point(grid.rows - 1, c));
    }
    for (int r = grid.rows - 2; r > 0; --r) {
        pts.push_back(point(r, 0));
    }
    return pts;
}

std::optional<double> estimatePageAngleDeg(const FlattenerGrid& grid, int imgWidth, int imgHeight)
{
    std::vector<double> angles;
    std::vector<double> xs;
    std::vector<double> ys;
    const int rowIds[2] = {0, grid.rows - 1};
    for (int r : rowIds) {
        for (int c = 0; c < grid.cols - 1; ++c) {
            const std::size_t i = (static_cast<std::size_t>(r) * static_cast<std::size_t>(grid.cols)
                                   + static_cast<std::size_t>(c))
                * 2U;
            const double dx = ((grid.data[i + 2U] - grid.data[i]) * static_cast<double>(imgWidth)) * 0.5;
            const double dy = ((grid.data[i + 3U] - grid.data[i + 1U]) * static_cast<double>(imgHeight)) * 0.5;
            const double len = std::hypot(dx, dy);
            if (len > 0.0) {
                xs.push_back(dx / len);
                ys.push_back(dy / len);
                angles.push_back(std::atan2(dy, dx));
            }
        }
    }
    if (angles.empty() || std::hypot(meanVec(xs), meanVec(ys)) < 0.5) {
        return std::nullopt;
    }
    const double center = std::atan2(meanVec(ys), meanVec(xs));
    std::vector<double> offsets;
    offsets.reserve(angles.size());
    for (double a : angles) {
        offsets.push_back(std::atan2(std::sin(a - center), std::cos(a - center)));
    }
    std::sort(offsets.begin(), offsets.end());
    const std::size_t drop = offsets.size() / 4U;
    double sum = 0.0;
    const std::size_t end = offsets.size() - drop;
    for (std::size_t i = drop; i < end; ++i) {
        sum += offsets[i];
    }
    const double trimmedMean = (end > drop) ? (sum / static_cast<double>(end - drop)) : 0.0;
    return ((center + trimmedMean) * 180.0) / kPi;
}

FlattenerPlacement buildTightPlacement(
    const FlattenerGrid& grid,
    int imgWidth,
    int imgHeight,
    double angleDeg,
    double margin)
{
    const double theta = (angleDeg * kPi) / 180.0;
    const double cosT = std::cos(theta);
    const double sinT = std::sin(theta);

    const auto pts = gridOutline(grid, imgWidth, imgHeight);
    double loX = std::numeric_limits<double>::infinity();
    double loY = std::numeric_limits<double>::infinity();
    double hiX = -std::numeric_limits<double>::infinity();
    double hiY = -std::numeric_limits<double>::infinity();
    for (const Point2D& pt : pts) {
        const double fx = cosT * pt.x + sinT * pt.y;
        const double fy = -sinT * pt.x + cosT * pt.y;
        loX = std::min(loX, fx);
        loY = std::min(loY, fy);
        hiX = std::max(hiX, fx);
        hiY = std::max(hiY, fy);
    }
    const double width = (hiX - loX) * (1.0 + 2.0 * margin);
    const double height = (hiY - loY) * (1.0 + 2.0 * margin);
    const double cx = (loX + hiX) * 0.5;
    const double cy = (loY + hiY) * 0.5;
    const double iw = static_cast<double>(imgWidth);
    const double ih = static_cast<double>(imgHeight);

    FlattenerPlacement p;
    p.matrix = {
        (cosT * width) / iw,
        (-sinT * height) / iw,
        (sinT * width) / ih,
        (cosT * height) / ih
    };
    p.offset = {
        (2.0 * (cosT * cx - sinT * cy)) / iw - 1.0,
        (2.0 * (sinT * cx + cosT * cy)) / ih - 1.0
    };
    p.width = width;
    p.height = height;
    return p;
}

std::vector<std::vector<int>> findPageComponents(const float* probability, int gateH, int gateW)
{
    const int total = gateW * gateH;
    std::vector<std::uint8_t> visited(static_cast<std::size_t>(total), 0);
    std::vector<int> queue(static_cast<std::size_t>(total), 0);
    std::vector<std::vector<int>> found;

    for (int start = 0; start < total; ++start) {
        if (visited[static_cast<std::size_t>(start)] || probability[start] < 0.5f) {
            continue;
        }
        int read = 0;
        int write = 1;
        queue[0] = start;
        visited[static_cast<std::size_t>(start)] = 1;
        while (read < write) {
            const int i = queue[static_cast<std::size_t>(read++)];
            const int x = i % gateW;
            const int y = i / gateW;
            const int neighbors[4] = {
                (x > 0) ? (i - 1) : -1,
                (x < gateW - 1) ? (i + 1) : -1,
                (y > 0) ? (i - gateW) : -1,
                (y < gateH - 1) ? (i + gateW) : -1
            };
            for (int n : neighbors) {
                if (n >= 0 && !visited[static_cast<std::size_t>(n)] && probability[n] >= 0.5f) {
                    visited[static_cast<std::size_t>(n)] = 1;
                    queue[static_cast<std::size_t>(write++)] = n;
                }
            }
        }
        found.emplace_back(queue.begin(), queue.begin() + write);
    }

    std::sort(found.begin(), found.end(), [](const std::vector<int>& a, const std::vector<int>& b) {
        return a.size() > b.size();
    });
    return found;
}

std::optional<FlattenerBox> findPageBox(
    const float* probability,
    int gateH,
    int gateW,
    int imgWidth,
    int imgHeight)
{
    const auto comps = findPageComponents(probability, gateH, gateW);
    if (comps.empty()
        || static_cast<double>(comps[0].size()) < static_cast<double>(gateW * gateH) * 0.03) {
        return std::nullopt;
    }
    FlattenerBox box = cellsToBox(comps[0], gateH, gateW, imgWidth, imgHeight);
    return box.valid() ? std::optional<FlattenerBox>(box) : std::nullopt;
}

bool isGateSplit(const std::vector<std::vector<int>>& components)
{
    if (components.size() <= 1U) {
        return false;
    }
    std::size_t total = 0;
    for (const auto& c : components) {
        total += c.size();
    }
    if (total == 0U) {
        return false;
    }
    return (static_cast<double>(components[0].size()) / static_cast<double>(total)) < kSplitDominance;
}

std::optional<FlattenerBox> findSplitPageBox(
    const FlattenerGrid& grid,
    const std::vector<std::vector<int>>& components,
    int gateH,
    int gateW,
    int imgWidth,
    int imgHeight)
{
    const auto poly = gridOutlinePolygon(grid, imgWidth, imgHeight);
    for (const Point2D& pt : poly) {
        if (!std::isfinite(pt.x) || !std::isfinite(pt.y)) {
            return std::nullopt;
        }
    }
    std::vector<std::uint8_t> inside(static_cast<std::size_t>(gateW * gateH), 0);
    int cells = 0;
    for (int y = 0; y < gateH; ++y) {
        const double py = ((static_cast<double>(y) + 0.5) / static_cast<double>(gateH)) * static_cast<double>(imgHeight);
        for (int x = 0; x < gateW; ++x) {
            const double px = ((static_cast<double>(x) + 0.5) / static_cast<double>(gateW)) * static_cast<double>(imgWidth);
            if (insidePolygon(poly, px, py)) {
                inside[static_cast<std::size_t>(y * gateW + x)] = 1;
                ++cells;
            }
        }
    }
    if (cells <= 0) {
        return std::nullopt;
    }

    bool held = false;
    int paper = 0;
    const double minCompCells = static_cast<double>(gateW * gateH) * kSplitMinArea;
    for (const auto& piece : components) {
        int within = 0;
        for (int idx : piece) {
            within += inside[static_cast<std::size_t>(idx)];
        }
        paper += within;
        if (static_cast<double>(piece.size()) >= minCompCells) {
            if ((static_cast<double>(within) / static_cast<double>(piece.size())) >= kSplitMinInside) {
                held = true;
            }
        }
    }
    if (!held || (static_cast<double>(paper) / static_cast<double>(cells)) < kSplitMinPrecision) {
        return std::nullopt;
    }

    double l = std::numeric_limits<double>::infinity();
    double r = -std::numeric_limits<double>::infinity();
    double t = std::numeric_limits<double>::infinity();
    double b = -std::numeric_limits<double>::infinity();
    for (const Point2D& pt : poly) {
        l = std::min(l, pt.x);
        r = std::max(r, pt.x);
        t = std::min(t, pt.y);
        b = std::max(b, pt.y);
    }
    const double mx = (r - l) * 0.04;
    const double my = (b - t) * 0.04;
    FlattenerBox box;
    box.left = static_cast<int>(std::floor(std::max(0.0, l - mx)));
    box.top = static_cast<int>(std::floor(std::max(0.0, t - my)));
    box.right = static_cast<int>(std::ceil(std::min(static_cast<double>(imgWidth), r + mx)));
    box.bottom = static_cast<int>(std::ceil(std::min(static_cast<double>(imgHeight), b + my)));
    return box.valid() ? std::optional<FlattenerBox>(box) : std::nullopt;
}

Point2D sampleGridPoint(const FlattenerGrid& grid, double u, double v) noexcept
{
    const double x = clampVal(u, 0.0, 1.0) * static_cast<double>(grid.cols - 1);
    const double y = clampVal(v, 0.0, 1.0) * static_cast<double>(grid.rows - 1);
    return Point2D{
        bilinearSample(grid.data.data(), grid.cols, grid.rows, x, y, 2, 0),
        bilinearSample(grid.data.data(), grid.cols, grid.rows, x, y, 2, 1)
    };
}

QString validateGrid(const FlattenerGrid& grid)
{
    for (double v : grid.data) {
        if (!std::isfinite(v)) {
            return QStringLiteral("无法估算书页曲面形状，请尝试更清晰的图像。");
        }
    }
    const auto& g = grid.data;
    for (int y = 0; y < grid.rows - 1; ++y) {
        for (int x = 0; x < grid.cols - 1; ++x) {
            const std::size_t a = (static_cast<std::size_t>(y) * static_cast<std::size_t>(grid.cols)
                                   + static_cast<std::size_t>(x))
                * 2U;
            const std::size_t b = a + 2U;
            const std::size_t c = a + static_cast<std::size_t>(grid.cols) * 2U;
            const std::size_t d = c + 2U;

            const std::size_t quads[4][4] = {
                {a, b, a, c},
                {a, b, b, d},
                {c, d, a, c},
                {c, d, b, d}
            };
            for (const auto& q : quads) {
                const double det = (g[q[1]] - g[q[0]]) * (g[q[3] + 1U] - g[q[2] + 1U])
                    - (g[q[1] + 1U] - g[q[0] + 1U]) * (g[q[3]] - g[q[2]]);
                if (det <= 1e-10) {
                    return QStringLiteral("预测的书页网格存在自相交折叠，请确保书页四边完整可见。");
                }
            }
        }
    }
    int outside = 0;
    for (int y = 0; y < 64; ++y) {
        const double vv = (static_cast<double>(y) + 0.5) / 64.0;
        for (int x = 0; x < 64; ++x) {
            const Point2D pt = sampleGridPoint(grid, (static_cast<double>(x) + 0.5) / 64.0, vv);
            if (std::abs(pt.x) > 1.0 || std::abs(pt.y) > 1.0) {
                ++outside;
            }
        }
    }
    if (static_cast<double>(outside) / 4096.0 > 0.05) {
        return QStringLiteral("书页超出画面范围过多，请保留完整书页后重试。");
    }
    return {};
}

bool computeOutputSize(
    const FlattenerGrid& grid,
    int srcWidth,
    int srcHeight,
    int maxSide,
    int maxPixels,
    int& outHeight,
    int& outWidth)
{
    auto dist = [&](std::size_t a, std::size_t b) noexcept {
        return std::hypot(
            ((grid.data[a] - grid.data[b]) * static_cast<double>(srcWidth)) * 0.5,
            ((grid.data[a + 1U] - grid.data[b + 1U]) * static_cast<double>(srcHeight)) * 0.5);
    };

    std::vector<double> rows;
    rows.reserve(static_cast<std::size_t>(grid.rows));
    double maxRowLen = 0.0;
    for (int r = 0; r < grid.rows; ++r) {
        double len = 0.0;
        for (int c = 1; c < grid.cols; ++c) {
            const std::size_t cur = (static_cast<std::size_t>(r) * static_cast<std::size_t>(grid.cols)
                                     + static_cast<std::size_t>(c))
                * 2U;
            len += dist(cur, cur - 2U);
        }
        rows.push_back(len);
        maxRowLen = std::max(maxRowLen, len);
    }

    std::vector<double> cols;
    cols.reserve(static_cast<std::size_t>(grid.cols));
    for (int c = 0; c < grid.cols; ++c) {
        double len = 0.0;
        for (int r = 1; r < grid.rows; ++r) {
            const std::size_t cur = (static_cast<std::size_t>(r) * static_cast<std::size_t>(grid.cols)
                                     + static_cast<std::size_t>(c))
                * 2U;
            const std::size_t prev = (static_cast<std::size_t>(r - 1) * static_cast<std::size_t>(grid.cols)
                                      + static_cast<std::size_t>(c))
                * 2U;
            len += dist(cur, prev);
        }
        cols.push_back(len);
    }

    const double meanCols = meanVec(cols);
    const double meanRows = meanVec(rows);
    double aspect = (meanCols > 0.0) ? (meanRows / meanCols) : 0.0;
    if (!std::isfinite(aspect) || aspect < 0.15 || aspect > 6.0 || maxRowLen < 16.0 || meanCols < 16.0) {
        return false;
    }

    const std::array<double, 8> candidates = {
        1.0 / kSqrt2,
        152.0 / 225.0,
        128.0 / 188.0,
        8.5 / 11.0,
        kSqrt2,
        225.0 / 152.0,
        188.0 / 128.0,
        11.0 / 8.5
    };
    double bestCand = candidates[0];
    double bestRel = std::abs(aspect - bestCand) / bestCand;
    for (double cand : candidates) {
        const double rel = std::abs(aspect - cand) / cand;
        if (rel < bestRel) {
            bestRel = rel;
            bestCand = cand;
        }
    }
    if (bestRel <= 0.015) {
        aspect = bestCand;
    }

    const double continuousW = maxRowLen;
    const double continuousH = continuousW / aspect;
    const double scale = std::min({
        1.0,
        static_cast<double>(maxSide) / std::max(continuousW, continuousH),
        std::sqrt(static_cast<double>(maxPixels) / (continuousW * continuousH))
    });

    int width = std::max(
        1,
        (scale == 1.0)
            ? static_cast<int>(jsRound(continuousW))
            : static_cast<int>(std::floor(continuousW * scale)));
    int height = std::max(1, static_cast<int>(jsRound(static_cast<double>(width) / aspect)));
    while (width > 1
           && (std::max(width, height) > maxSide
               || static_cast<std::int64_t>(width) * static_cast<std::int64_t>(height) > maxPixels)) {
        --width;
        height = std::max(1, static_cast<int>(jsRound(static_cast<double>(width) / aspect)));
    }
    outWidth = width;
    outHeight = height;
    return true;
}

FlattenerPixels renderFlattenedImage(
    const FlattenerPixels& image,
    const FlattenerGrid& grid,
    int outHeight,
    int outWidth)
{
    FlattenerPixels out;
    out.width = outWidth;
    out.height = outHeight;
    out.data.resize(static_cast<std::size_t>(outWidth) * static_cast<std::size_t>(outHeight) * 4U);

    const double invW = 1.0 / static_cast<double>(outWidth);
    const double invH = 1.0 / static_cast<double>(outHeight);

    parallelForRows(outHeight, 128, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const double v = (static_cast<double>(y) + 0.5) * invH;
            const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(outWidth);
            for (int x = 0; x < outWidth; ++x) {
                const Point2D q = sampleGridPoint(grid, (static_cast<double>(x) + 0.5) * invW, v);
                const double qxf = static_cast<double>(static_cast<float>(q.x));
                const double qyf = static_cast<double>(static_cast<float>(q.y));
                const double sx = ((qxf + 1.0) * static_cast<double>(image.width)) * 0.5 - 0.5;
                const double sy = ((qyf + 1.0) * static_cast<double>(image.height)) * 0.5 - 0.5;
                const std::size_t dst = (rowOff + static_cast<std::size_t>(x)) * 4U;
                for (int c = 0; c < 3; ++c) {
                    const double val = bilinearSample(image.data.data(), image.width, image.height, sx, sy, 4, c);
                    out.data[dst + static_cast<std::size_t>(c)] = clampU8(std::floor(val + 0.5));
                }
                out.data[dst + 3U] = 255;
            }
        }
    });
    return out;
}

std::optional<FlattenerDistortion> computeGridDistortion(
    const FlattenerGrid& grid,
    int imgWidth,
    int imgHeight)
{
    const int rows = grid.rows;
    const int cols = grid.cols;
    const std::size_t n = static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols);
    if (rows < 2 || cols < 2) {
        return std::nullopt;
    }

    std::vector<double> u(n);
    std::vector<double> v(n);
    std::vector<double> x(n);
    std::vector<double> y(n);
    double mx = 0.0;
    double my = 0.0;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const std::size_t i = static_cast<std::size_t>(r) * static_cast<std::size_t>(cols)
                + static_cast<std::size_t>(c);
            u[i] = static_cast<double>(c) / static_cast<double>(cols - 1);
            v[i] = static_cast<double>(r) / static_cast<double>(rows - 1);
            x[i] = ((grid.data[2U * i] + 1.0) * static_cast<double>(imgWidth)) * 0.5;
            y[i] = ((grid.data[2U * i + 1U] + 1.0) * static_cast<double>(imgHeight)) * 0.5;
            mx += x[i] / static_cast<double>(n);
            my += y[i] / static_cast<double>(n);
        }
    }

    double spread = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        spread += std::hypot(x[i] - mx, y[i] - my) / static_cast<double>(n);
    }
    const double s = kSqrt2 / std::max(spread, 1e-9);
    std::vector<double> px(n);
    std::vector<double> py(n);
    for (std::size_t i = 0; i < n; ++i) {
        px[i] = (x[i] - mx) * s;
        py[i] = (y[i] - my) * s;
    }

    std::vector<double> w(n, 1.0);
    std::vector<double> h;
    std::vector<std::vector<double>> hDesign(2U * n, std::vector<double>(8U, 0.0));
    std::vector<double> hTarget(2U * n, 0.0);
    std::vector<double> hWeights(2U * n, 1.0);
    for (std::size_t i = 0; i < n; ++i) {
        auto& r0 = hDesign[2U * i];
        r0[0] = u[i];
        r0[1] = v[i];
        r0[2] = 1.0;
        r0[6] = -u[i] * px[i];
        r0[7] = -v[i] * px[i];
        hTarget[2U * i] = px[i];

        auto& r1 = hDesign[2U * i + 1U];
        r1[3] = u[i];
        r1[4] = v[i];
        r1[5] = 1.0;
        r1[6] = -u[i] * py[i];
        r1[7] = -v[i] * py[i];
        hTarget[2U * i + 1U] = py[i];
    }

    for (int round = 0; round < 3; ++round) {
        for (std::size_t i = 0; i < n; ++i) {
            hWeights[2U * i] = w[i];
            hWeights[2U * i + 1U] = w[i];
        }
        h = weightedLeastSquares(hDesign, hTarget, hWeights);
        if (h.size() != 8U) {
            return std::nullopt;
        }
        std::vector<double> errors(n);
        for (std::size_t i = 0; i < n; ++i) {
            const double d = h[6] * u[i] + h[7] * v[i] + 1.0;
            errors[i] = std::hypot(
                (h[0] * u[i] + h[1] * v[i] + h[2]) / d - px[i],
                (h[3] * u[i] + h[4] * v[i] + h[5]) / d - py[i]);
        }
        w = tukeyWeights(errors);
    }

    const double a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    const double inv[9] = {
        e - f * k,
        c * k - b,
        b * f - c * e,
        f * g - d,
        a - c * g,
        c * d - a * f,
        d * k - e * g,
        b * g - a * k,
        a * e - b * d
    };

    std::vector<double> du(n);
    std::vector<double> dv(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double z = inv[6] * px[i] + inv[7] * py[i] + inv[8];
        if (!(std::abs(z) > 1e-12)) {
            return std::nullopt;
        }
        du[i] = (inv[0] * px[i] + inv[1] * py[i] + inv[2]) / z - u[i];
        dv[i] = (inv[3] * px[i] + inv[4] * py[i] + inv[5]) / z - v[i];
    }

    std::vector<std::vector<double>> basisDesign(n, std::vector<double>(10U, 0.0));
    for (std::size_t i = 0; i < n; ++i) {
        const double ss = 2.0 * u[i] - 1.0;
        const double tt = 2.0 * v[i] - 1.0;
        const double ss2 = ss * ss;
        const double tt2 = tt * tt;
        basisDesign[i] = {1.0, ss, tt, ss2, ss * tt, tt2, ss2 * ss, ss2 * tt, ss * tt2, tt2 * tt};
    }

    w.assign(n, 1.0);
    std::vector<double> residual(2U * n, 0.0);
    for (int round = 0; round < 3; ++round) {
        const auto su = weightedLeastSquares(basisDesign, du, w);
        const auto sv = weightedLeastSquares(basisDesign, dv, w);
        if (su.size() != 10U || sv.size() != 10U) {
            return std::nullopt;
        }
        std::vector<double> sizes(n);
        for (std::size_t i = 0; i < n; ++i) {
            double fu = 0.0;
            double fv = 0.0;
            for (std::size_t j = 0; j < 10U; ++j) {
                fu += basisDesign[i][j] * su[j];
                fv += basisDesign[i][j] * sv[j];
            }
            residual[2U * i] = du[i] - fu;
            residual[2U * i + 1U] = dv[i] - fv;
            sizes[i] = std::hypot(residual[2U * i], residual[2U * i + 1U]);
        }
        w = tukeyWeights(sizes);
    }

    FlattenerDistortion res;
    for (std::size_t i = 0; i < n; ++i) {
        res.bend = std::max(res.bend, std::hypot(residual[2U * i], residual[2U * i + 1U]));
    }

    auto at = [&](int r, int col, int axis) noexcept {
        return residual[2U * (static_cast<std::size_t>(r) * static_cast<std::size_t>(cols)
                              + static_cast<std::size_t>(col))
                        + static_cast<std::size_t>(axis)];
    };

    std::vector<double> strains;
    strains.reserve(n);
    for (int r = 0; r < rows; ++r) {
        for (int col = 0; col < cols; ++col) {
            const int r0 = std::max(0, r - 1);
            const int r1 = std::min(rows - 1, r + 1);
            const int c0 = std::max(0, col - 1);
            const int c1 = std::min(cols - 1, col + 1);
            double sum = 0.0;
            for (int axis = 0; axis < 2; ++axis) {
                const double dEu = (at(r, c1, axis) - at(r, c0, axis))
                    / (static_cast<double>(c1 - c0) / static_cast<double>(cols - 1));
                const double dEv = (at(r1, col, axis) - at(r0, col, axis))
                    / (static_cast<double>(r1 - r0) / static_cast<double>(rows - 1));
                sum += dEu * dEu + dEv * dEv;
            }
            const double val = std::sqrt(sum);
            strains.push_back(val);
            res.strain = std::max(res.strain, val);
        }
    }
    std::sort(strains.begin(), strains.end());
    res.strain95 = strains[std::min(strains.size() - 1U, static_cast<std::size_t>(strains.size() * 95U / 100U))];

    for (int r = 0; r < rows; ++r) {
        for (int col = 0; col < cols; ++col) {
            if (r > 0 && r < rows - 1 && col > 0 && col < cols - 1) {
                continue;
            }
            const double nu = (col == 0) ? 1.0 : (col == cols - 1 ? -1.0 : 0.0);
            const double nv = (r == 0) ? 1.0 : (r == rows - 1 ? -1.0 : 0.0);
            const double inward = (at(r, col, 0) * nu + at(r, col, 1) * nv) / std::hypot(nu, nv);
            res.notch = std::max(res.notch, inward);
        }
    }
    return res;
}

std::vector<std::vector<Point2D>> detectCornerGaps(
    const float* probability,
    int gateW,
    int gateH,
    int imgWidth,
    int imgHeight,
    double minGap)
{
    const auto comps = findPageComponents(probability, gateH, gateW);
    if (comps.empty()) {
        return {};
    }
    const double sx = static_cast<double>(imgWidth) / static_cast<double>(gateW);
    const double sy = static_cast<double>(imgHeight) / static_cast<double>(gateH);
    std::vector<Point2D> cells;
    cells.reserve(comps[0].size() * 4U);
    for (int idx : comps[0]) {
        const double x = static_cast<double>(idx % gateW);
        const double y = static_cast<double>(idx / gateW);
        cells.push_back(Point2D{x * sx, y * sy});
        cells.push_back(Point2D{(x + 1.0) * sx, y * sy});
        cells.push_back(Point2D{x * sx, (y + 1.0) * sy});
        cells.push_back(Point2D{(x + 1.0) * sx, (y + 1.0) * sy});
    }
    const auto outlineHull = convexHull(std::move(cells));
    if (outlineHull.size() < 4U) {
        return {};
    }

    auto meet = [](const Point2D& a, const Point2D& b, const Point2D& c, const Point2D& d)
        -> std::optional<Point2D> {
        const double d1x = b.x - a.x;
        const double d1y = b.y - a.y;
        const double d2x = d.x - c.x;
        const double d2y = d.y - c.y;
        const double den = d1x * d2y - d1y * d2x;
        if (std::abs(den) < 1e-9) {
            return std::nullopt;
        }
        const double t = ((c.x - a.x) * d2y - (c.y - a.y) * d2x) / den;
        return Point2D{a.x + t * d1x, a.y + t * d1y};
    };

    std::vector<Point2D> quad = outlineHull;
    while (quad.size() > 4U) {
        bool hasPick = false;
        double pickAdded = std::numeric_limits<double>::infinity();
        std::size_t pickIdx = 0;
        Point2D pickQ{};
        const std::size_t n = quad.size();
        for (std::size_t i = 0; i < n; ++i) {
            const auto q = meet(
                quad[(i + n - 1U) % n],
                quad[i],
                quad[(i + 1U) % n],
                quad[(i + 2U) % n]);
            if (!q.has_value()) {
                continue;
            }
            const double added = polygonArea({quad[i], *q, quad[(i + 1U) % n]});
            if (!hasPick || added < pickAdded) {
                hasPick = true;
                pickAdded = added;
                pickIdx = i;
                pickQ = *q;
            }
        }
        if (!hasPick) {
            break;
        }
        quad[pickIdx] = pickQ;
        quad.erase(quad.begin() + static_cast<std::ptrdiff_t>((pickIdx + 1U) % quad.size()));
    }
    if (quad.size() != 4U) {
        return {};
    }

    const double area = polygonArea(quad);
    const double near = 0.25 * std::sqrt(area);
    std::vector<std::vector<Point2D>> gaps;
    for (const Point2D& corner : quad) {
        std::vector<Point2D> around;
        for (const Point2D& p : outlineHull) {
            if (std::hypot(p.x - corner.x, p.y - corner.y) < near) {
                around.push_back(p);
            }
        }
        if (around.size() < 2U) {
            continue;
        }
        around.push_back(corner);
        auto gap = convexHull(std::move(around));
        if (gap.size() >= 3U && polygonArea(gap) >= minGap * area) {
            gaps.push_back(std::move(gap));
        }
    }
    return gaps;
}

CornerFillRestore fillCornerGaps(
    FlattenerPixels& image,
    const std::vector<std::vector<Point2D>>& gaps,
    const float* probability,
    int gateW,
    int gateH)
{
    CornerFillRestore restore;
    const int width = image.width;
    const int height = image.height;
    auto isPage = [&](int x, int y) noexcept {
        const double gx = ((static_cast<double>(x) + 0.5) * static_cast<double>(gateW)) / static_cast<double>(width) - 0.5;
        const double gy = ((static_cast<double>(y) + 0.5) * static_cast<double>(gateH)) / static_cast<double>(height) - 0.5;
        return bilinearSample(probability, gateW, gateH, gx, gy, 1, 0) >= 0.5;
    };

    for (const auto& gap : gaps) {
        if (gap.size() < 3U) {
            continue;
        }
        double minX = gap[0].x;
        double maxX = gap[0].x;
        double minY = gap[0].y;
        double maxY = gap[0].y;
        for (const Point2D& p : gap) {
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
        }
        const int x0 = std::max(0, static_cast<int>(std::floor(minX)));
        const int x1 = std::min(width - 1, static_cast<int>(std::ceil(maxX)));
        const int y0 = std::max(0, static_cast<int>(std::floor(minY)));
        const int y1 = std::min(height - 1, static_cast<int>(std::ceil(maxY)));
        const double gx = static_cast<double>(x1 - x0) * 0.6;
        const double gy = static_cast<double>(y1 - y0) * 0.6;

        std::vector<std::array<std::uint8_t, 3>> sample;
        const int sy0 = std::max(0, static_cast<int>(std::floor(static_cast<double>(y0) - gy)));
        const int sy1 = std::min(height - 1, static_cast<int>(std::floor(static_cast<double>(y1) + gy)));
        const int sx0 = std::max(0, static_cast<int>(std::floor(static_cast<double>(x0) - gx)));
        const int sx1 = std::min(width - 1, static_cast<int>(std::floor(static_cast<double>(x1) + gx)));
        for (int y = sy0; y <= sy1; y += 4) {
            for (int x = sx0; x <= sx1; x += 4) {
                if (isPage(x, y)) {
                    const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width)
                                             + static_cast<std::size_t>(x))
                        * 4U;
                    sample.push_back({image.data[off], image.data[off + 1U], image.data[off + 2U]});
                }
            }
        }
        if (sample.size() < 20U) {
            continue;
        }
        std::sort(sample.begin(), sample.end(), [](const auto& a, const auto& b) {
            return (static_cast<int>(a[0]) + a[1] + a[2]) < (static_cast<int>(b[0]) + b[1] + b[2]);
        });
        const std::size_t startIdx = (sample.size() * 7U) / 10U;
        const std::size_t count = sample.size() - startIdx;
        double sumR = 0.0;
        double sumG = 0.0;
        double sumB = 0.0;
        for (std::size_t k = startIdx; k < sample.size(); ++k) {
            sumR += sample[k][0];
            sumG += sample[k][1];
            sumB += sample[k][2];
        }
        const std::uint8_t cr = clampU8(jsRound(sumR / static_cast<double>(count)));
        const std::uint8_t cg = clampU8(jsRound(sumG / static_cast<double>(count)));
        const std::uint8_t cb = clampU8(jsRound(sumB / static_cast<double>(count)));

        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                if (insidePolygon(gap, static_cast<double>(x), static_cast<double>(y)) && !isPage(x, y)) {
                    const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width)
                                             + static_cast<std::size_t>(x))
                        * 4U;
                    restore.saved.push_back(CornerFillRestore::SavedPixel{
                        off, image.data[off], image.data[off + 1U], image.data[off + 2U]
                    });
                    image.data[off + 0U] = cr;
                    image.data[off + 1U] = cg;
                    image.data[off + 2U] = cb;
                }
            }
        }
    }
    return restore;
}

FlattenerOrientViews buildOrientationViews(
    const FlattenerPixels& image,
    const FlattenerPlacement& placement,
    const FlattenerOrientConfig& config)
{
    const std::size_t imgPx = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height);
    std::vector<float> gray(imgPx);
    for (std::size_t i = 0; i < imgPx; ++i) {
        // PIL's fixed-point ITU-R 601 conversion
        const int r = image.data[i * 4U + 0U];
        const int g = image.data[i * 4U + 1U];
        const int b = image.data[i * 4U + 2U];
        gray[i] = static_cast<float>((r * 19595 + g * 38470 + b * 7471 + 32768) >> 16);
    }

    struct GrayLevel {
        std::vector<float> data;
        int width = 0;
        int height = 0;
        int factor = 1;
    };
    std::unordered_map<int, GrayLevel> levels;
    levels.emplace(1, GrayLevel{gray, image.width, image.height, 1});

    auto getLevel = [&](double density) -> const GrayLevel& {
        const int factor = std::max(
            1,
            std::min({
                static_cast<int>(std::floor(density / 1.5)),
                image.width / 2,
                image.height / 2
            }));
        auto it = levels.find(factor);
        if (it != levels.end()) {
            return it->second;
        }
        GrayLevel lv;
        lv.width = image.width / factor;
        lv.height = image.height / factor;
        lv.factor = factor;
        lv.data.resize(static_cast<std::size_t>(lv.width) * static_cast<std::size_t>(lv.height));
        const double invArea = 1.0 / static_cast<double>(factor * factor);
        for (int y = 0; y < lv.height; ++y) {
            for (int x = 0; x < lv.width; ++x) {
                double sum = 0.0;
                for (int j = 0; j < factor; ++j) {
                    const std::size_t rowOff = static_cast<std::size_t>(y * factor + j)
                            * static_cast<std::size_t>(image.width)
                        + static_cast<std::size_t>(x * factor);
                    for (int i = 0; i < factor; ++i) {
                        sum += static_cast<double>(gray[rowOff + static_cast<std::size_t>(i)]);
                    }
                }
                lv.data[static_cast<std::size_t>(y) * static_cast<std::size_t>(lv.width) + static_cast<std::size_t>(x)]
                    = static_cast<float>(sum * invArea);
            }
        }
        auto [inserted, _] = levels.emplace(factor, std::move(lv));
        return inserted->second;
    };

    const double w = placement.width;
    const double h = placement.height;
    auto inside = [w, h](double x, double y) noexcept {
        return x >= -1e-9 && x <= w + 1e-9 && y >= -1e-9 && y <= h + 1e-9;
    };

    auto makeSampler = [&](double density) {
        const GrayLevel& src = getLevel(density);
        return [&src, &image, &placement, &config, w, h, inside](double x, double y) noexcept -> float {
            if (!inside(x, y)) {
                return static_cast<float>(config.padValue);
            }
            const Point2D q = placedPoint(placement, (2.0 * x) / w - 1.0, (2.0 * y) / h - 1.0);
            const float nx = static_cast<float>(
                ((q.x + 1.0) * static_cast<double>(image.width)) / static_cast<double>(src.width * src.factor) - 1.0);
            const float ny = static_cast<float>(
                ((q.y + 1.0) * static_cast<double>(image.height)) / static_cast<double>(src.height * src.factor) - 1.0);
            const double val = bilinearSample(
                src.data.data(),
                src.width,
                src.height,
                ((static_cast<double>(nx) + 1.0) * static_cast<double>(src.width)) * 0.5 - 0.5,
                ((static_cast<double>(ny) + 1.0) * static_cast<double>(src.height)) * 0.5 - 0.5,
                1,
                0);
            return static_cast<float>(std::floor(val + 0.5));
        };
    };

    const int side = config.globalSize;
    const double scale = static_cast<double>(side) / std::max(w, h);
    const double left = (static_cast<double>(side) - w * scale) * 0.5;
    const double top = (static_cast<double>(side) - h * scale) * 0.5;

    FlattenerOrientViews out;
    out.globalView.resize(static_cast<std::size_t>(side) * static_cast<std::size_t>(side));
    std::vector<std::uint8_t> mask(out.globalView.size(), 0);
    auto readGlobal = makeSampler(1.0 / scale);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const double px = (static_cast<double>(x) + 0.5 - left) / scale;
            const double py = (static_cast<double>(y) + 0.5 - top) / scale;
            const std::size_t idx = static_cast<std::size_t>(y) * static_cast<std::size_t>(side)
                + static_cast<std::size_t>(x);
            mask[idx] = inside(px, py) ? 1 : 0;
            out.globalView[idx] = readGlobal(px, py);
        }
    }

    const int gSize = config.energyGrid;
    std::vector<std::uint32_t> count(static_cast<std::size_t>(gSize * gSize), 0);
    std::vector<double> total(static_cast<std::size_t>(gSize * gSize), 0.0);
    std::vector<double> squares(static_cast<std::size_t>(gSize * gSize), 0.0);

    for (int y = 1; y < side - 1; ++y) {
        for (int x = 1; x < side - 1; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(side)
                + static_cast<std::size_t>(x);
            if (!mask[i] || !mask[i - 1U] || !mask[i + 1U]
                || !mask[i - static_cast<std::size_t>(side)]
                || !mask[i + static_cast<std::size_t>(side)]) {
                continue;
            }
            const double mag = std::hypot(
                static_cast<double>(out.globalView[i + 1U] - out.globalView[i - 1U]),
                static_cast<double>(out.globalView[i + static_cast<std::size_t>(side)]
                                    - out.globalView[i - static_cast<std::size_t>(side)]));
            const int c = std::clamp(
                static_cast<int>(std::floor((((static_cast<double>(x) + 0.5 - left) / scale) / w) * gSize)),
                0,
                gSize - 1);
            const int r = std::clamp(
                static_cast<int>(std::floor((((static_cast<double>(y) + 0.5 - top) / scale) / h) * gSize)),
                0,
                gSize - 1);
            const std::size_t cell = static_cast<std::size_t>(r * gSize + c);
            ++count[cell];
            total[cell] += mag;
            squares[cell] += mag * mag;
        }
    }

    std::vector<float> energy(static_cast<std::size_t>(gSize * gSize), 0.0f);
    for (std::size_t i = 0; i < energy.size(); ++i) {
        if (count[i] >= 4U) {
            const double n = static_cast<double>(count[i]);
            const double mean = total[i] / n;
            const double var = std::max(0.0, squares[i] / n - mean * mean);
            energy[i] = static_cast<float>(std::sqrt(var));
        }
    }

    std::vector<int> candidates;
    for (int y = 1; y < gSize - 1; ++y) {
        for (int x = 1; x < gSize - 1; ++x) {
            candidates.push_back(y * gSize + x);
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(), [&](int a, int b) {
        return energy[static_cast<std::size_t>(a)] > energy[static_cast<std::size_t>(b)];
    });
    const int numPatches = std::min(config.patches, static_cast<int>(candidates.size()));

    const int patch = config.patchSize;
    const double step = std::max(w, h) / static_cast<double>(config.pageLongSide);
    auto readPatch = makeSampler(step);
    out.patches.assign(
        static_cast<std::size_t>(config.patches) * static_cast<std::size_t>(patch) * static_cast<std::size_t>(patch),
        static_cast<float>(config.padValue));
    for (int k = 0; k < numPatches; ++k) {
        const int cell = candidates[static_cast<std::size_t>(k)];
        const double cx = ((static_cast<double>(cell % gSize) + 0.5) * w) / static_cast<double>(gSize);
        const double cy = ((static_cast<double>(cell / gSize) + 0.5) * h) / static_cast<double>(gSize);
        const std::size_t kOff = static_cast<std::size_t>(k) * static_cast<std::size_t>(patch)
            * static_cast<std::size_t>(patch);
        for (int y = 0; y < patch; ++y) {
            const double sy = cy + (static_cast<double>(y) + 0.5 - static_cast<double>(patch) * 0.5) * step;
            const std::size_t rOff = kOff + static_cast<std::size_t>(y) * static_cast<std::size_t>(patch);
            for (int x = 0; x < patch; ++x) {
                const double sx = cx + (static_cast<double>(x) + 0.5 - static_cast<double>(patch) * 0.5) * step;
                out.patches[rOff + static_cast<std::size_t>(x)] = readPatch(sx, sy);
            }
        }
    }
    return out;
}

double computeSharpenAmount(double density) noexcept
{
    if (!std::isfinite(density) || density < 1.0) {
        return 0.0;
    }
    return std::min(1.0, 0.3 + 0.5 * (density - 1.0));
}

FlattenerPixels sharpenFlattenedImage(const FlattenerPixels& image, double amount)
{
    if (amount <= 0.0 || image.width <= 0 || image.height <= 0) {
        return image;
    }
    const int width = image.width;
    const int height = image.height;
    const std::size_t n = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);

    std::vector<float> luma(n);
    for (std::size_t i = 0; i < n; ++i) {
        luma[i] = static_cast<float>(
            (static_cast<double>(image.data[i * 4U + 0U]) * 299.0
             + static_cast<double>(image.data[i * 4U + 1U]) * 587.0
             + static_cast<double>(image.data[i * 4U + 2U]) * 114.0)
            / 1000.0);
    }

    const int radius = static_cast<int>(std::ceil(kSharpenSigma * 3.0));
    std::vector<float> weights(static_cast<std::size_t>(radius * 2 + 1));
    double wTotal = 0.0;
    for (int i = -radius; i <= radius; ++i) {
        const double w = std::exp(-static_cast<double>(i * i) / (2.0 * kSharpenSigma * kSharpenSigma));
        weights[static_cast<std::size_t>(i + radius)] = static_cast<float>(w);
        wTotal += w;
    }
    for (float& w : weights) {
        w = static_cast<float>(static_cast<double>(w) / wTotal);
    }

    std::vector<float> across(n);
    parallelForRows(height, 128, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
            for (int x = 0; x < width; ++x) {
                double sum = 0.0;
                for (int k = -radius; k <= radius; ++k) {
                    const int sx = std::clamp(x + k, 0, width - 1);
                    sum += static_cast<double>(luma[rowOff + static_cast<std::size_t>(sx)])
                        * static_cast<double>(weights[static_cast<std::size_t>(k + radius)]);
                }
                across[rowOff + static_cast<std::size_t>(x)] = static_cast<float>(sum);
            }
        }
    });

    FlattenerPixels out;
    out.width = width;
    out.height = height;
    out.data.resize(image.data.size());

    parallelForRows(height, 128, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
            for (int x = 0; x < width; ++x) {
                double blurred = 0.0;
                for (int k = -radius; k <= radius; ++k) {
                    const int sy = std::clamp(y + k, 0, height - 1);
                    blurred += static_cast<double>(
                                   across[static_cast<std::size_t>(sy) * static_cast<std::size_t>(width)
                                          + static_cast<std::size_t>(x)])
                        * static_cast<double>(weights[static_cast<std::size_t>(k + radius)]);
                }
                const std::size_t idx = rowOff + static_cast<std::size_t>(x);
                const double detail = static_cast<double>(luma[idx]) - blurred;
                const int step = (std::abs(detail) <= kSharpenThreshold)
                    ? 0
                    : static_cast<int>(jsRound(detail * amount));
                const std::size_t off = idx * 4U;
                out.data[off + 0U] = clampU8(static_cast<double>(image.data[off + 0U]) + step);
                out.data[off + 1U] = clampU8(static_cast<double>(image.data[off + 1U]) + step);
                out.data[off + 2U] = clampU8(static_cast<double>(image.data[off + 2U]) + step);
                out.data[off + 3U] = image.data[off + 3U];
            }
        }
    });
    return out;
}

} // namespace yh::algo::flattener
