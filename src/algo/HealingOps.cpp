#include "algo/HealingOps.h"

#include "algo/BlendOps.h"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace yh::algo {

namespace {

struct Float4 {
    float c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

struct Float2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Coord2i {
    int x = 0;
    int y = 0;
};

struct XorShift32 {
    std::uint32_t state = 0x9E3779B9U;

    explicit XorShift32(std::uint32_t seed) noexcept
        : state(seed != 0U ? seed : 0x9E3779B9U)
    {
    }

    std::uint32_t nextU32() noexcept
    {
        std::uint32_t x = state;
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        state = x;
        return x;
    }

    int nextInt(int bound) noexcept
    {
        return (bound > 0) ? static_cast<int>(nextU32() % static_cast<std::uint32_t>(bound)) : 0;
    }
};

inline float lumaOf(const Float4& p) noexcept
{
    return 0.299f * p.c[0] + 0.587f * p.c[1] + 0.114f * p.c[2];
}

// 感知加权 RGB 平方差（绿通道权重 4、蓝 3、红 2）
inline float perceptualDistSq(const Float4& a, const Float4& b) noexcept
{
    const float dr = a.c[0] - b.c[0];
    const float dg = a.c[1] - b.c[1];
    const float db = a.c[2] - b.c[2];
    return 2.0f * dr * dr + 4.0f * dg * dg + 3.0f * db * db;
}

// 2D 积分图（前缀和），用于 O(1) 判定任意 (2P+1)x(2P+1) 补丁是否完全不含空洞/透明像素
struct IntegralMap {
    int width = 0;
    int height = 0;
    std::vector<int> sum;

    void build(int w, int h, const std::vector<std::uint8_t>& binary)
    {
        width = w;
        height = h;
        sum.assign(static_cast<std::size_t>(w + 1) * static_cast<std::size_t>(h + 1), 0);
        const int stride = w + 1;
        for (int y = 0; y < h; ++y) {
            int rowAcc = 0;
            const std::uint8_t* srcRow = binary.data() + static_cast<std::size_t>(y) * w;
            const int* prevRow = sum.data() + static_cast<std::size_t>(y) * stride;
            int* curRow = sum.data() + static_cast<std::size_t>(y + 1) * stride;
            for (int x = 0; x < w; ++x) {
                rowAcc += (srcRow[x] != 0) ? 1 : 0;
                curRow[x + 1] = prevRow[x + 1] + rowAcc;
            }
        }
    }

    int rectSum(int x0, int y0, int x1, int y1) const noexcept
    {
        const int cx0 = std::clamp(x0, 0, width - 1);
        const int cy0 = std::clamp(y0, 0, height - 1);
        const int cx1 = std::clamp(x1, 0, width - 1);
        const int cy1 = std::clamp(y1, 0, height - 1);
        if (cx0 > cx1 || cy0 > cy1) {
            return 0;
        }
        const int stride = width + 1;
        return sum[static_cast<std::size_t>(cy1 + 1) * stride + (cx1 + 1)]
            - sum[static_cast<std::size_t>(cy0) * stride + (cx1 + 1)]
            - sum[static_cast<std::size_t>(cy1 + 1) * stride + cx0]
            + sum[static_cast<std::size_t>(cy0) * stride + cx0];
    }
};

// =========================================================================
// 核心求解器 1：多重网格 V-Cycle 散度泊松求解器
// 精确求解：d(p) * u(p) - sum_{q in N(p) ∩ Ω} u(q) = b(p)
// 既可直接求解调和方程 Δu = 0，也可在像素级无损 Shift-Map 基础上求解完整泊松方程
// Δu = div(v)，确保 100% 保留原始高频纸纹与笔触清晰度，同时零接缝融合边界与块间明暗差！
// =========================================================================

struct PoissonGridLevel {
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> hole;
    std::vector<std::uint8_t> knownValid;
    std::vector<std::uint8_t> deg; // 每个像素的有效 4-邻域计数 (Dirichlet + 内部)
    std::vector<int> evenUnknowns;
    std::vector<int> oddUnknowns;
};

void buildPoissonGridLevel(
    int w,
    int h,
    std::vector<std::uint8_t> hole,
    std::vector<std::uint8_t> knownValid,
    PoissonGridLevel& out)
{
    out.w = w;
    out.h = h;
    out.hole = std::move(hole);
    out.knownValid = std::move(knownValid);
    const std::size_t total = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    out.deg.assign(total, 0);
    out.evenUnknowns.clear();
    out.oddUnknowns.clear();
    out.evenUnknowns.reserve(total / 4U + 16U);
    out.oddUnknowns.reserve(total / 4U + 16U);

    for (int y = 0; y < h; ++y) {
        const int rowBase = y * w;
        for (int x = 0; x < w; ++x) {
            const int idx = rowBase + x;
            const std::size_t ui = static_cast<std::size_t>(idx);
            if (out.hole[ui] == 0) {
                continue;
            }
            std::uint8_t d = 0;
            if (x > 0 && (out.hole[ui - 1U] != 0 || out.knownValid[ui - 1U] != 0)) ++d;
            if (x + 1 < w && (out.hole[ui + 1U] != 0 || out.knownValid[ui + 1U] != 0)) ++d;
            if (y > 0 && (out.hole[ui - static_cast<std::size_t>(w)] != 0 || out.knownValid[ui - static_cast<std::size_t>(w)] != 0)) ++d;
            if (y + 1 < h && (out.hole[ui + static_cast<std::size_t>(w)] != 0 || out.knownValid[ui + static_cast<std::size_t>(w)] != 0)) ++d;
            out.deg[ui] = d;
            if (((x + y) & 1) == 0) {
                out.evenUnknowns.push_back(idx);
            } else {
                out.oddUnknowns.push_back(idx);
            }
        }
    }
}

void smoothPoissonRedBlack(
    const PoissonGridLevel& lv,
    const std::vector<Float4>& rhs,
    std::vector<Float4>& u,
    int iterations,
    float omega)
{
    const int w = lv.w;
    const int h = lv.h;
    const auto& hole = lv.hole;
    const auto& deg = lv.deg;

    auto sweep = [&](const std::vector<int>& list) {
        for (int idx : list) {
            const std::size_t ui = static_cast<std::size_t>(idx);
            const std::uint8_t d = deg[ui];
            if (d == 0) {
                continue;
            }
            const int x = idx % w;
            const int y = idx / w;
            Float4 sum = rhs[ui];

            if (x > 0 && hole[ui - 1U] != 0) {
                const Float4& n = u[ui - 1U];
                for (int k = 0; k < 4; ++k) sum.c[k] += n.c[k];
            }
            if (x + 1 < w && hole[ui + 1U] != 0) {
                const Float4& n = u[ui + 1U];
                for (int k = 0; k < 4; ++k) sum.c[k] += n.c[k];
            }
            if (y > 0 && hole[ui - static_cast<std::size_t>(w)] != 0) {
                const Float4& n = u[ui - static_cast<std::size_t>(w)];
                for (int k = 0; k < 4; ++k) sum.c[k] += n.c[k];
            }
            if (y + 1 < h && hole[ui + static_cast<std::size_t>(w)] != 0) {
                const Float4& n = u[ui + static_cast<std::size_t>(w)];
                for (int k = 0; k < 4; ++k) sum.c[k] += n.c[k];
            }

            const float invD = 1.0f / static_cast<float>(d);
            Float4& cur = u[ui];
            if (omega == 1.0f) {
                for (int k = 0; k < 4; ++k) {
                    cur.c[k] = sum.c[k] * invD;
                }
            } else {
                for (int k = 0; k < 4; ++k) {
                    cur.c[k] += omega * (sum.c[k] * invD - cur.c[k]);
                }
            }
        }
    };

    for (int it = 0; it < iterations; ++it) {
        sweep(lv.evenUnknowns);
        sweep(lv.oddUnknowns);
    }
}

void vCyclePoissonRecursive(
    const std::vector<PoissonGridLevel>& hierarchy,
    std::size_t levelIdx,
    const std::vector<Float4>& rhs,
    std::vector<Float4>& u)
{
    const PoissonGridLevel& lv = hierarchy[levelIdx];
    const std::size_t numUnknowns = lv.evenUnknowns.size() + lv.oddUnknowns.size();
    if (numUnknowns == 0) {
        return;
    }

    // 最粗层直接高精度 SOR 求解
    if (levelIdx + 1U >= hierarchy.size()) {
        smoothPoissonRedBlack(lv, rhs, u, 60, 1.55f);
        return;
    }

    // 1. 前光滑（适度超松弛加速边界残差向内部扩散，便于粗网格完整捕获）
    smoothPoissonRedBlack(lv, rhs, u, 6, 1.35f);

    // 2. 计算细网格残差 r = b - A * u 并限制至粗网格 (粗网格网格间距 2h -> 算子缩放 1/4 -> 粗 RHS 乘 4)
    const PoissonGridLevel& coarse = hierarchy[levelIdx + 1U];
    const std::size_t cTotal = static_cast<std::size_t>(coarse.w) * static_cast<std::size_t>(coarse.h);
    std::vector<Float4> cRhs(cTotal);
    std::vector<int> cCnt(cTotal, 0);

    const int w = lv.w;
    const int h = lv.h;
    auto accumulateResidual = [&](const std::vector<int>& list) {
        for (int idx : list) {
            const std::size_t ui = static_cast<std::size_t>(idx);
            const std::uint8_t d = lv.deg[ui];
            if (d == 0) {
                continue;
            }
            const int x = idx % w;
            const int y = idx / w;
            const int cx = x / 2;
            const int cy = y / 2;
            const std::size_t ci = static_cast<std::size_t>(cy) * coarse.w + cx;
            if (coarse.hole[ci] == 0) {
                continue;
            }

            Float4 au{};
            for (int k = 0; k < 4; ++k) {
                au.c[k] = static_cast<float>(d) * u[ui].c[k];
            }
            if (x > 0 && lv.hole[ui - 1U] != 0) {
                for (int k = 0; k < 4; ++k) au.c[k] -= u[ui - 1U].c[k];
            }
            if (x + 1 < w && lv.hole[ui + 1U] != 0) {
                for (int k = 0; k < 4; ++k) au.c[k] -= u[ui + 1U].c[k];
            }
            if (y > 0 && lv.hole[ui - static_cast<std::size_t>(w)] != 0) {
                for (int k = 0; k < 4; ++k) au.c[k] -= u[ui - static_cast<std::size_t>(w)].c[k];
            }
            if (y + 1 < h && lv.hole[ui + static_cast<std::size_t>(w)] != 0) {
                for (int k = 0; k < 4; ++k) au.c[k] -= u[ui + static_cast<std::size_t>(w)].c[k];
            }

            for (int k = 0; k < 4; ++k) {
                cRhs[ci].c[k] += (rhs[ui].c[k] - au.c[k]);
            }
            ++cCnt[ci];
        }
    };
    accumulateResidual(lv.evenUnknowns);
    accumulateResidual(lv.oddUnknowns);

    for (std::size_t ci = 0; ci < cTotal; ++ci) {
        if (cCnt[ci] > 0) {
            const float scale = 4.0f / static_cast<float>(cCnt[ci]);
            for (int k = 0; k < 4; ++k) {
                cRhs[ci].c[k] *= scale;
            }
        }
    }

    // 3. 递归求解粗网格误差修正 A_c * e_c = r_c (齐次 Dirichlet 边界 e_c = 0)
    std::vector<Float4> cErr(cTotal);
    vCyclePoissonRecursive(hierarchy, levelIdx + 1U, cRhs, cErr);

    // 4. 双线性延拓误差修正回细网格
    auto prolongateAndAdd = [&](const std::vector<int>& list) {
        for (int idx : list) {
            const int x = idx % w;
            const int y = idx / w;
            const float gx = (static_cast<float>(x) + 0.5f) * 0.5f - 0.5f;
            const float gy = (static_cast<float>(y) + 0.5f) * 0.5f - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(gx)), 0, coarse.w - 1);
            const int y0 = std::clamp(static_cast<int>(std::floor(gy)), 0, coarse.h - 1);
            const int x1 = std::min(x0 + 1, coarse.w - 1);
            const int y1 = std::min(y0 + 1, coarse.h - 1);
            const float wx1 = std::clamp(gx - static_cast<float>(x0), 0.0f, 1.0f);
            const float wy1 = std::clamp(gy - static_cast<float>(y0), 0.0f, 1.0f);
            const float wx0 = 1.0f - wx1;
            const float wy0 = 1.0f - wy1;

            const std::size_t cIdx[4] = {
                static_cast<std::size_t>(y0) * coarse.w + x0,
                static_cast<std::size_t>(y0) * coarse.w + x1,
                static_cast<std::size_t>(y1) * coarse.w + x0,
                static_cast<std::size_t>(y1) * coarse.w + x1,
            };
            const float wt[4] = {wx0 * wy0, wx1 * wy0, wx0 * wy1, wx1 * wy1};

            Float4 corr{};
            float wSum = 0.0f;
            for (int n = 0; n < 4; ++n) {
                const std::size_t ci = cIdx[n];
                if (coarse.hole[ci] != 0) {
                    for (int k = 0; k < 4; ++k) {
                        corr.c[k] += cErr[ci].c[k] * wt[n];
                    }
                    wSum += wt[n];
                } else if (coarse.knownValid[ci] != 0) {
                    // 齐次 Dirichlet 边界误差恒为 0，计入权重保证向边界平滑衰减
                    wSum += wt[n];
                }
            }
            if (wSum > 1e-6f) {
                const float invW = 1.0f / wSum;
                Float4& cur = u[static_cast<std::size_t>(idx)];
                for (int k = 0; k < 4; ++k) {
                    cur.c[k] += corr.c[k] * invW;
                }
            }
        }
    };
    prolongateAndAdd(lv.evenUnknowns);
    prolongateAndAdd(lv.oddUnknowns);

    // 5. 后光滑
    smoothPoissonRedBlack(lv, rhs, u, 6, 1.35f);
}

std::vector<PoissonGridLevel> buildPoissonHierarchy(
    int width,
    int height,
    const std::vector<std::uint8_t>& hole,
    const std::vector<std::uint8_t>& knownValid)
{
    std::vector<PoissonGridLevel> levels;
    levels.reserve(8);
    levels.emplace_back();
    buildPoissonGridLevel(width, height, hole, knownValid, levels.back());

    while ((levels.back().w > 10 || levels.back().h > 10)
           && (levels.back().evenUnknowns.size() + levels.back().oddUnknowns.size()) > 48U) {
        const PoissonGridLevel& fine = levels.back();
        const int cw = (fine.w + 1) / 2;
        const int ch = (fine.h + 1) / 2;
        const std::size_t cTotal = static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch);

        std::vector<std::uint8_t> cHole(cTotal, 0);
        std::vector<std::uint8_t> cKnown(cTotal, 0);
        int cUnknownCount = 0;

        for (int cy = 0; cy < ch; ++cy) {
            const int fy0 = cy * 2;
            const int fy1 = std::min(fy0 + 1, fine.h - 1);
            for (int cx = 0; cx < cw; ++cx) {
                const int fx0 = cx * 2;
                const int fx1 = std::min(fx0 + 1, fine.w - 1);
                int knownCnt = 0;
                int holeCnt = 0;
                for (int fy = fy0; fy <= fy1; ++fy) {
                    for (int fx = fx0; fx <= fx1; ++fx) {
                        const std::size_t fi = static_cast<std::size_t>(fy) * fine.w + fx;
                        if (fine.hole[fi] != 0) {
                            ++holeCnt;
                        } else if (fine.knownValid[fi] != 0) {
                            ++knownCnt;
                        }
                    }
                }
                const std::size_t ci = static_cast<std::size_t>(cy) * cw + cx;
                if (holeCnt > 0 && holeCnt >= knownCnt) {
                    cHole[ci] = 1;
                    ++cUnknownCount;
                } else if (knownCnt > 0) {
                    cKnown[ci] = 1;
                }
            }
        }
        if (cUnknownCount == 0) {
            break;
        }
        levels.emplace_back();
        buildPoissonGridLevel(cw, ch, std::move(cHole), std::move(cKnown), levels.back());
    }
    return levels;
}

// 求解纯调和方程 Δu = 0 (Ω 内), u|∂Ω = origF|∂Ω（用于初始光照基底与 Alpha 平滑）
void solveHarmonicFill(
    const std::vector<PoissonGridLevel>& hierarchy,
    const std::vector<Float4>& origF,
    std::vector<Float4>& outU)
{
    const PoissonGridLevel& lv = hierarchy.front();
    const int w = lv.w;
    const int h = lv.h;
    const std::size_t total = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);

    std::vector<Float4> rhs(total);
    Float4 bndMean{};
    int bndCnt = 0;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * w + x;
            if (lv.hole[idx] == 0) {
                continue;
            }
            auto addDirichlet = [&](int nx, int ny) {
                const std::size_t ni = static_cast<std::size_t>(ny) * w + nx;
                if (lv.hole[ni] == 0 && lv.knownValid[ni] != 0) {
                    for (int k = 0; k < 4; ++k) {
                        rhs[idx].c[k] += origF[ni].c[k];
                        bndMean.c[k] += origF[ni].c[k];
                    }
                    ++bndCnt;
                }
            };
            if (x > 0) addDirichlet(x - 1, y);
            if (x + 1 < w) addDirichlet(x + 1, y);
            if (y > 0) addDirichlet(x, y - 1);
            if (y + 1 < h) addDirichlet(x, y + 1);
        }
    }

    outU = origF;
    if (bndCnt > 0) {
        const float inv = 1.0f / static_cast<float>(bndCnt);
        for (int k = 0; k < 4; ++k) {
            bndMean.c[k] *= inv;
        }
        for (std::size_t i = 0; i < total; ++i) {
            if (lv.hole[i] != 0) {
                outU[i] = bndMean;
            }
        }
    }

    for (int vc = 0; vc < 4; ++vc) {
        vCyclePoissonRecursive(hierarchy, 0U, rhs, outU);
    }
    smoothPoissonRedBlack(lv, rhs, outU, 8, 1.25f);
}

// 基于像素级无损 Shift-Map (offX, offY) 构造精确梯度散度场并执行泊松无缝融合：
// - 同一偏移块内部：v_pq = F(p + d) - F(q + d)，100% 保持原始像素锐度与宣纸颗粒！
// - 不同偏移块接缝：v_pq = 0.5 * ((F(p+d_p)-F(q+d_p)) + (F(p+d_q)-F(q+d_q)))，既消除块间色差/亮差接缝，又不引入糊感！
// - 空洞外边界 ∂Ω：v_pq = F(p + d_p) - F(q + d_p)，边缘过渡零接缝且纹理锐利直至最外 1px！
void solvePoissonFromShiftMap(
    const std::vector<PoissonGridLevel>& hierarchy,
    const std::vector<Float4>& origF,
    const std::vector<Float4>& harmonicBase,
    const std::vector<int>& offX,
    const std::vector<int>& offY,
    std::vector<Float4>& outU)
{
    const PoissonGridLevel& lv = hierarchy.front();
    const int w = lv.w;
    const int h = lv.h;
    const std::size_t total = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);

    auto isValidSourcePixel = [&](int sx, int sy) noexcept -> bool {
        if (sx < 0 || sx >= w || sy < 0 || sy >= h) {
            return false;
        }
        const std::size_t si = static_cast<std::size_t>(sy) * w + sx;
        return lv.hole[si] == 0 && lv.knownValid[si] != 0;
    };

    outU = origF;
    std::vector<Float4> rhs(total);

    // 1. 先将像素级无损拷贝 F(p + d_p) 写入初值 u，加速泊松求解收敛
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * w + x;
            if (lv.hole[idx] == 0) {
                continue;
            }
            const int sx = x + offX[idx];
            const int sy = y + offY[idx];
            if (isValidSourcePixel(sx, sy)) {
                outU[idx] = origF[static_cast<std::size_t>(sy) * w + sx];
                outU[idx].c[3] = harmonicBase[idx].c[3];
            } else {
                outU[idx] = harmonicBase[idx];
            }
        }
    }

    // 2. 对每个空洞像素组装泊松右端项 b(p) = sum_{q in ∂Ω} F(q) + sum_{q in N(p)} v_pq
    constexpr int kDirs[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t pi = static_cast<std::size_t>(y) * w + x;
            if (lv.hole[pi] == 0) {
                continue;
            }

            const int pdx = offX[pi];
            const int pdy = offY[pi];
            const bool pSrcOk = isValidSourcePixel(x + pdx, y + pdy);
            const Float4 pSrc = pSrcOk
                ? origF[static_cast<std::size_t>(y + pdy) * w + (x + pdx)]
                : harmonicBase[pi];

            Float4 b{};
            for (const auto& dir : kDirs) {
                const int nx = x + dir[0];
                const int ny = y + dir[1];
                if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
                    continue;
                }
                const std::size_t qi = static_cast<std::size_t>(ny) * w + nx;
                const bool qHole = (lv.hole[qi] != 0);
                const bool qKnown = (!qHole && lv.knownValid[qi] != 0);
                if (!qHole && !qKnown) {
                    continue; // Neumann 边界
                }

                if (qKnown) {
                    // Dirichlet 已知边界贡献 F(q)
                    for (int k = 0; k < 3; ++k) {
                        b.c[k] += origF[qi].c[k];
                    }
                    b.c[3] += origF[qi].c[3];
                    // 外边界梯度引导：使用源补丁自身的局部纹理梯度 F(p+d_p) - F(q+d_p)
                    if (pSrcOk && isValidSourcePixel(nx + pdx, ny + pdy)) {
                        const Float4& qSrcFromP = origF[static_cast<std::size_t>(ny + pdy) * w + (nx + pdx)];
                        for (int k = 0; k < 3; ++k) {
                            b.c[k] += (pSrc.c[k] - qSrcFromP.c[k]);
                        }
                    }
                } else {
                    // 内部邻边 (p, q)
                    const int qdx = offX[qi];
                    const int qdy = offY[qi];
                    if (pdx == qdx && pdy == qdy) {
                        // 同一连贯偏移块：100% 原始像素锐利梯度
                        if (pSrcOk && isValidSourcePixel(nx + pdx, ny + pdy)) {
                            const Float4& qSrcFromP = origF[static_cast<std::size_t>(ny + pdy) * w + (nx + pdx)];
                            for (int k = 0; k < 3; ++k) {
                                b.c[k] += (pSrc.c[k] - qSrcFromP.c[k]);
                            }
                        }
                    } else {
                        // 块间接缝：对两侧块各自的自然局部梯度取均值（消除块间明暗阶跃而绝不模糊纹理！）
                        float grad[3] = {0.0f, 0.0f, 0.0f};
                        int gCnt = 0;
                        if (pSrcOk && isValidSourcePixel(nx + pdx, ny + pdy)) {
                            const Float4& qSrcFromP = origF[static_cast<std::size_t>(ny + pdy) * w + (nx + pdx)];
                            for (int k = 0; k < 3; ++k) {
                                grad[k] += (pSrc.c[k] - qSrcFromP.c[k]);
                            }
                            ++gCnt;
                        }
                        if (isValidSourcePixel(x + qdx, y + qdy) && isValidSourcePixel(nx + qdx, ny + qdy)) {
                            const Float4& pSrcFromQ = origF[static_cast<std::size_t>(y + qdy) * w + (x + qdx)];
                            const Float4& qSrcFromQ = origF[static_cast<std::size_t>(ny + qdy) * w + (nx + qdx)];
                            for (int k = 0; k < 3; ++k) {
                                grad[k] += (pSrcFromQ.c[k] - qSrcFromQ.c[k]);
                            }
                            ++gCnt;
                        }
                        if (gCnt > 0) {
                            const float invG = 1.0f / static_cast<float>(gCnt);
                            for (int k = 0; k < 3; ++k) {
                                b.c[k] += grad[k] * invG;
                            }
                        }
                    }
                }
            }
            rhs[pi] = b;
        }
    }

    // 3. 6 轮多重网格 V-Cycle 精确求解泊松方程（消除大面积明暗色差同时保持 100% 原始像素锐度）
    for (int vc = 0; vc < 6; ++vc) {
        vCyclePoissonRecursive(hierarchy, 0U, rhs, outU);
    }
    smoothPoissonRedBlack(lv, rhs, outU, 8, 1.35f);

    for (std::size_t i = 0; i < total; ++i) {
        if (lv.hole[i] != 0) {
            outU[i].c[0] = std::clamp(outU[i].c[0], 0.0f, 255.0f);
            outU[i].c[1] = std::clamp(outU[i].c[1], 0.0f, 255.0f);
            outU[i].c[2] = std::clamp(outU[i].c[2], 0.0f, 255.0f);
            outU[i].c[3] = std::clamp(harmonicBase[i].c[3], 0.0f, 255.0f);
        }
    }
}

// =========================================================================
// 辅助工具：按当前图像计算亮度梯度（用于 Adobe Image Melding 风格边缘结构对齐）
// =========================================================================

std::vector<Float2> computeLumaGradients(int w, int h, const std::vector<Float4>& img)
{
    std::vector<Float2> grad(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    for (int y = 0; y < h; ++y) {
        const int ym = std::max(0, y - 1);
        const int yp = std::min(h - 1, y + 1);
        for (int x = 0; x < w; ++x) {
            const int xm = std::max(0, x - 1);
            const int xp = std::min(w - 1, x + 1);
            const float gx = 0.5f * (lumaOf(img[static_cast<std::size_t>(y) * w + xp])
                                     - lumaOf(img[static_cast<std::size_t>(y) * w + xm]));
            const float gy = 0.5f * (lumaOf(img[static_cast<std::size_t>(yp) * w + x])
                                     - lumaOf(img[static_cast<std::size_t>(ym) * w + x]));
            grad[static_cast<std::size_t>(y) * w + x] = Float2{gx, gy};
        }
    }
    return grad;
}

// =========================================================================
// 模式 1：内容识别（PS 2020 级多尺度连贯 Shift-Map PatchMatch + 散度泊松无缝融合）
// 彻底杜绝 49 补丁均值投票导致的糊感：每个像素直接取连贯偏移场的无损源像素与源梯度！
// =========================================================================

struct ShiftMapLevel {
    int w = 0;
    int h = 0;
    std::vector<Float4> origF;
    std::vector<Float4> work;
    std::vector<Float2> origGrad;
    std::vector<Float2> workGrad;
    std::vector<std::uint8_t> hole;
    std::vector<std::uint8_t> knownValid;
    std::vector<int> offX;
    std::vector<int> offY;
    std::vector<float> cost;
};

// 从外环边界快速搜寻一组高连贯性候选全局平移，作为最粗层的优质语义种子（避免随机碎点）
std::vector<Coord2i> findBoundarySeedShifts(
    int w,
    int h,
    const std::vector<std::uint8_t>& hole,
    const std::vector<std::uint8_t>& knownValid,
    const std::vector<Float4>& origF,
    const std::vector<std::uint8_t>& validSourceMap,
    int patchRadius)
{
    std::vector<Coord2i> boundaryPts;
    std::vector<Coord2i> holePts;
    int hx0 = w, hy0 = h, hx1 = -1, hy1 = -1;

    for (int y = patchRadius; y < h - patchRadius; ++y) {
        for (int x = patchRadius; x < w - patchRadius; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * w + x;
            if (hole[idx] != 0) {
                holePts.push_back(Coord2i{x, y});
                hx0 = std::min(hx0, x);
                hy0 = std::min(hy0, y);
                hx1 = std::max(hx1, x);
                hy1 = std::max(hy1, y);
            } else if (knownValid[idx] != 0) {
                if ((x > 0 && hole[idx - 1U] != 0)
                    || (x + 1 < w && hole[idx + 1U] != 0)
                    || (y > 0 && hole[idx - static_cast<std::size_t>(w)] != 0)
                    || (y + 1 < h && hole[idx + static_cast<std::size_t>(w)] != 0)) {
                    boundaryPts.push_back(Coord2i{x, y});
                }
            }
        }
    }
    if (holePts.empty() || boundaryPts.empty()) {
        return {};
    }

    std::vector<Coord2i> sampleBnd;
    const std::size_t bStride = std::max<std::size_t>(1U, boundaryPts.size() / 64U);
    for (std::size_t i = 0; i < boundaryPts.size(); i += bStride) {
        sampleBnd.push_back(boundaryPts[i]);
    }
    std::vector<Coord2i> sampleHole;
    const std::size_t hStride = std::max<std::size_t>(1U, holePts.size() / 48U);
    for (std::size_t i = 0; i < holePts.size(); i += hStride) {
        sampleHole.push_back(holePts[i]);
    }

    const int holeW = hx1 - hx0 + 1;
    const int holeH = hy1 - hy0 + 1;
    const int maxDx = std::min(w - 1, holeW + 48);
    const int maxDy = std::min(h - 1, holeH + 48);
    const int step = std::max(2, std::max(maxDx, maxDy) / 18);

    struct RankedShift {
        int dx = 0;
        int dy = 0;
        float score = std::numeric_limits<float>::max();
    };
    std::vector<RankedShift> allRanked;
    allRanked.reserve(256);

    for (int dy = -maxDy; dy <= maxDy; dy += step) {
        for (int dx = -maxDx; dx <= maxDx; dx += step) {
            if (dx == 0 && dy == 0) {
                continue;
            }
            int okHole = 0;
            for (const Coord2i& hp : sampleHole) {
                const int sx = hp.x + dx;
                const int sy = hp.y + dy;
                if (sx >= patchRadius && sx < w - patchRadius && sy >= patchRadius && sy < h - patchRadius
                    && validSourceMap[static_cast<std::size_t>(sy) * w + sx] != 0) {
                    ++okHole;
                }
            }
            const float cov = static_cast<float>(okHole) / static_cast<float>(sampleHole.size());
            if (cov < 0.65f) {
                continue;
            }

            float ssd = 0.0f;
            int cnt = 0;
            for (const Coord2i& bp : sampleBnd) {
                const int sx = bp.x + dx;
                const int sy = bp.y + dy;
                if (sx >= 0 && sx < w && sy >= 0 && sy < h) {
                    const std::size_t si = static_cast<std::size_t>(sy) * w + sx;
                    if (hole[si] == 0 && knownValid[si] != 0) {
                        ssd += perceptualDistSq(origF[static_cast<std::size_t>(bp.y) * w + bp.x], origF[si]);
                        ++cnt;
                    }
                }
            }
            if (cnt < 3) {
                continue;
            }
            const float score = (ssd / static_cast<float>(cnt) + (1.0f - cov) * 40000.0f)
                * (1.0f + 0.002f * std::hypot(static_cast<float>(dx), static_cast<float>(dy)));
            allRanked.push_back(RankedShift{dx, dy, score});
        }
    }

    std::sort(allRanked.begin(), allRanked.end(), [](const RankedShift& a, const RankedShift& b) {
        return a.score < b.score;
    });

    // 挑选最多 8 个空间方向多样化的优质全局平移种子（避免全部扎堆在同一方位）
    const int minSeedGapSq = std::max(16, (std::max(holeW, holeH) / 3) * (std::max(holeW, holeH) / 3));
    std::vector<Coord2i> result;
    result.reserve(8);
    for (const RankedShift& cand : allRanked) {
        bool tooClose = false;
        for (const Coord2i& kept : result) {
            const int ddx = cand.dx - kept.x;
            const int ddy = cand.dy - kept.y;
            if (ddx * ddx + ddy * ddy < minSeedGapSq) {
                tooClose = true;
                break;
            }
        }
        if (!tooClose) {
            result.push_back(Coord2i{cand.dx, cand.dy});
            if (result.size() >= 8U) {
                break;
            }
        }
    }
    return result;
}

void runContentAwareShiftMap(
    int width,
    int height,
    const std::vector<PoissonGridLevel>& poissonHierarchy,
    const std::vector<std::uint8_t>& hole,
    const std::vector<std::uint8_t>& knownValid,
    const std::vector<Float4>& origF,
    const std::vector<Float4>& harmonicBase,
    std::vector<Float4>& outU)
{
    int hx0 = width;
    int hy0 = height;
    int hx1 = -1;
    int hy1 = -1;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (hole[static_cast<std::size_t>(y) * width + x] != 0) {
                hx0 = std::min(hx0, x);
                hy0 = std::min(hy0, y);
                hx1 = std::max(hx1, x);
                hy1 = std::max(hy1, y);
            }
        }
    }
    if (hx1 < hx0) {
        outU = origF;
        return;
    }

    const int holeMaxDim = std::max(hx1 - hx0 + 1, hy1 - hy0 + 1);
    int numLevels = 1;
    if (holeMaxDim > 180 && width >= 128 && height >= 128) {
        numLevels = 4;
    } else if (holeMaxDim > 88 && width >= 64 && height >= 64) {
        numLevels = 3;
    } else if (holeMaxDim > 34 && width >= 32 && height >= 32) {
        numLevels = 2;
    }

    std::vector<ShiftMapLevel> levels(static_cast<std::size_t>(numLevels));
    levels[0].w = width;
    levels[0].h = height;
    levels[0].origF = origF;
    levels[0].work = harmonicBase;
    levels[0].hole = hole;
    levels[0].knownValid = knownValid;

    for (int l = 1; l < numLevels; ++l) {
        const ShiftMapLevel& fine = levels[static_cast<std::size_t>(l - 1)];
        ShiftMapLevel& coarse = levels[static_cast<std::size_t>(l)];
        coarse.w = std::max(1, (fine.w + 1) / 2);
        coarse.h = std::max(1, (fine.h + 1) / 2);
        const std::size_t cTotal = static_cast<std::size_t>(coarse.w) * static_cast<std::size_t>(coarse.h);
        coarse.origF.resize(cTotal);
        coarse.work.resize(cTotal);
        coarse.hole.assign(cTotal, 0);
        coarse.knownValid.assign(cTotal, 0);

        for (int cy = 0; cy < coarse.h; ++cy) {
            const int fy0 = cy * 2;
            const int fy1 = std::min(fy0 + 1, fine.h - 1);
            for (int cx = 0; cx < coarse.w; ++cx) {
                const int fx0 = cx * 2;
                const int fx1 = std::min(fx0 + 1, fine.w - 1);

                Float4 knownAcc{};
                Float4 workAcc{};
                int knownCnt = 0;
                int allCnt = 0;
                int holeCnt = 0;

                for (int fy = fy0; fy <= fy1; ++fy) {
                    for (int fx = fx0; fx <= fx1; ++fx) {
                        const std::size_t fi = static_cast<std::size_t>(fy) * fine.w + fx;
                        for (int k = 0; k < 4; ++k) {
                            workAcc.c[k] += fine.work[fi].c[k];
                        }
                        ++allCnt;
                        if (fine.hole[fi] != 0) {
                            ++holeCnt;
                        } else if (fine.knownValid[fi] != 0) {
                            for (int k = 0; k < 4; ++k) {
                                knownAcc.c[k] += fine.origF[fi].c[k];
                            }
                            ++knownCnt;
                        }
                    }
                }

                const std::size_t ci = static_cast<std::size_t>(cy) * coarse.w + cx;
                if (allCnt > 0) {
                    const float invAll = 1.0f / static_cast<float>(allCnt);
                    for (int k = 0; k < 4; ++k) {
                        coarse.work[ci].c[k] = workAcc.c[k] * invAll;
                    }
                }
                if (holeCnt > 0) {
                    coarse.hole[ci] = 1;
                    coarse.origF[ci] = coarse.work[ci];
                } else if (knownCnt > 0) {
                    const float invK = 1.0f / static_cast<float>(knownCnt);
                    for (int k = 0; k < 4; ++k) {
                        coarse.origF[ci].c[k] = knownAcc.c[k] * invK;
                    }
                    coarse.work[ci] = coarse.origF[ci];
                    coarse.knownValid[ci] = 1;
                }
            }
        }
    }

    XorShift32 rng(0x51A7F31DU ^ static_cast<std::uint32_t>(width * 73856093) ^ static_cast<std::uint32_t>(height * 19349663));

    for (int l = numLevels - 1; l >= 0; --l) {
        ShiftMapLevel& lv = levels[static_cast<std::size_t>(l)];
        const int w = lv.w;
        const int h = lv.h;
        const std::size_t total = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);

        lv.origGrad = computeLumaGradients(w, h, lv.origF);

        std::vector<std::uint8_t> badMap(total, 0);
        for (std::size_t i = 0; i < total; ++i) {
            badMap[i] = (lv.hole[i] != 0 || lv.knownValid[i] == 0) ? 1 : 0;
        }
        IntegralMap badIntegral;
        badIntegral.build(w, h, badMap);

        // 优先使用 7x7 补丁 (P=3) 捕获完整结构/笔画方向，窄 ROI 自动退化
        int P = (l == numLevels - 1 && numLevels > 1) ? 2 : 3;
        std::vector<std::uint8_t> validSourceMap(total, 0);
        std::vector<Coord2i> validSources;

        while (P >= 0) {
            validSources.clear();
            std::fill(validSourceMap.begin(), validSourceMap.end(), 0);
            if (w > 2 * P && h > 2 * P) {
                for (int y = P; y < h - P; ++y) {
                    for (int x = P; x < w - P; ++x) {
                        if (badIntegral.rectSum(x - P, y - P, x + P, y + P) == 0) {
                            validSourceMap[static_cast<std::size_t>(y) * w + x] = 1;
                            validSources.push_back(Coord2i{x, y});
                        }
                    }
                }
            }
            if (validSources.size() >= 8U || (P == 0 && !validSources.empty())) {
                break;
            }
            --P;
        }

        if (validSources.empty()) {
            if (l == 0) {
                outU = harmonicBase;
                return;
            }
            continue;
        }

        // 所有空洞内像素都直接拥有 Shift-Map 偏移（含靠近 ROI 边界的像素，确保无遗漏）
        std::vector<Coord2i> holeCoords;
        holeCoords.reserve(total / 4U + 32U);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (lv.hole[static_cast<std::size_t>(y) * w + x] != 0) {
                    holeCoords.push_back(Coord2i{x, y});
                }
            }
        }
        if (holeCoords.empty()) {
            if (l == 0) {
                outU = origF;
                return;
            }
            continue;
        }

        auto isValidTargetShift = [&](int tx, int ty, int dx, int dy) noexcept -> bool {
            const int sx = tx + dx;
            const int sy = ty + dy;
            if (sx < P || sx >= w - P || sy < P || sy >= h - P) {
                return false;
            }
            return validSourceMap[static_cast<std::size_t>(sy) * w + sx] != 0;
        };

        lv.offX.assign(total, 0);
        lv.offY.assign(total, 0);
        lv.cost.assign(total, std::numeric_limits<float>::max());

        // 初始化偏移场：
        // - 有粗层时：直接按 2x 放大粗层连贯 Shift-Map（保持大块连贯，绝不打散成随机碎点！）
        // - 最粗层时：用外环全局边界匹配得到的优质连贯平移做初始种子！
        const bool hasCoarser = (l + 1 < numLevels) && !levels[static_cast<std::size_t>(l + 1)].offX.empty();
        std::vector<Coord2i> seedShifts;
        if (!hasCoarser) {
            seedShifts = findBoundarySeedShifts(w, h, lv.hole, lv.knownValid, lv.origF, validSourceMap, P);
        }

        for (const Coord2i& hc : holeCoords) {
            const std::size_t ti = static_cast<std::size_t>(hc.y) * w + hc.x;
            bool assigned = false;

            if (hasCoarser) {
                const ShiftMapLevel& coarse = levels[static_cast<std::size_t>(l + 1)];
                const int cx = std::min(hc.x / 2, coarse.w - 1);
                const int cy = std::min(hc.y / 2, coarse.h - 1);
                const std::size_t ci = static_cast<std::size_t>(cy) * coarse.w + cx;
                if (coarse.hole[ci] != 0) {
                    const int candDx = coarse.offX[ci] * 2;
                    const int candDy = coarse.offY[ci] * 2;
                    if (isValidTargetShift(hc.x, hc.y, candDx, candDy)) {
                        lv.offX[ti] = candDx;
                        lv.offY[ti] = candDy;
                        assigned = true;
                    } else {
                        // 在 2x 映射附近微调 [-2..2] 以保持偏移连贯而不跳变
                        for (int oy = -2; oy <= 2 && !assigned; ++oy) {
                            for (int ox = -2; ox <= 2 && !assigned; ++ox) {
                                if (isValidTargetShift(hc.x, hc.y, candDx + ox, candDy + oy)) {
                                    lv.offX[ti] = candDx + ox;
                                    lv.offY[ti] = candDy + oy;
                                    assigned = true;
                                }
                            }
                        }
                    }
                }
            }

            if (!assigned && !seedShifts.empty()) {
                // 在多样化全局平移种子中择优匹配局部调和基底与邻近已知边界（跨越明暗分界线时自动分区域对齐）
                float bestSeedScore = std::numeric_limits<float>::max();
                Coord2i bestSeed{0, 0};
                for (const Coord2i& s : seedShifts) {
                    if (!isValidTargetShift(hc.x, hc.y, s.x, s.y)) {
                        continue;
                    }
                    const int sx = hc.x + s.x;
                    const int sy = hc.y + s.y;
                    const float sc = perceptualDistSq(
                        lv.work[ti], lv.origF[static_cast<std::size_t>(sy) * w + sx]);
                    if (sc < bestSeedScore) {
                        bestSeedScore = sc;
                        bestSeed = s;
                        assigned = true;
                    }
                }
                if (assigned) {
                    lv.offX[ti] = bestSeed.x;
                    lv.offY[ti] = bestSeed.y;
                }
            }

            if (!assigned) {
                const Coord2i& pick = validSources[static_cast<std::size_t>(rng.nextInt(static_cast<int>(validSources.size())))];
                lv.offX[ti] = pick.x - hc.x;
                lv.offY[ti] = pick.y - hc.y;
            }
        }

        // 先根据初始连贯偏移场像素级无损填充 work，避免从模糊的 harmonicBase 起步导致偏好糊补丁！
        auto copyShiftMapToWork = [&]() {
            for (const Coord2i& hc : holeCoords) {
                const std::size_t ti = static_cast<std::size_t>(hc.y) * w + hc.x;
                const int sx = hc.x + lv.offX[ti];
                const int sy = hc.y + lv.offY[ti];
                if (sx >= 0 && sx < w && sy >= 0 && sy < h) {
                    lv.work[ti] = lv.origF[static_cast<std::size_t>(sy) * w + sx];
                }
            }
            lv.workGrad = computeLumaGradients(w, h, lv.work);
        };
        copyShiftMapToWork();

        // 全量纲归一化至「每像素感知加权 RGB²」尺度（与补丁半径 P 无关）：
        // - switchPenalty = 650/邻边，4 邻边合计 2600（≈17 灰阶等效偏置），彻底防止纸纹区域碎裂成糊状斑块
        // - 一旦遇到真正跨结构边界（如山体/墨线 Δ>=25，能量 >= 5600），仍能沿隐形最小色差缝精准切分！
        constexpr float kSwitchPenalty = 650.0f;
        constexpr float kSeamWeight = 0.75f;
        constexpr float kGradWeight = 4.5f;
        constexpr float kDistTieWeight = 0.02f;

        auto evaluateShiftCost = [&](int tx, int ty, int dx, int dy, float currentBest) -> float {
            const int sx = tx + dx;
            const int sy = ty + dy;

            // 1) Shift-Map MRF 邻域连贯与隐形接缝代价先算（可极速剪枝明显碎裂候选）
            float mrfCost = 0.0f;
            constexpr int kN4[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
            for (const auto& nd : kN4) {
                const int nx = tx + nd[0];
                const int ny = ty + nd[1];
                if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
                    continue;
                }
                const std::size_t ni = static_cast<std::size_t>(ny) * w + nx;
                if (lv.hole[ni] == 0) {
                    continue;
                }
                const int ndx = lv.offX[ni];
                const int ndy = lv.offY[ni];
                if (dx == ndx && dy == ndy) {
                    continue; // 同块零代价！
                }
                mrfCost += kSwitchPenalty;
                const int tsx2 = tx + ndx;
                const int tsy2 = ty + ndy;
                if (tsx2 >= 0 && tsx2 < w && tsy2 >= 0 && tsy2 < h) {
                    const std::size_t s1 = static_cast<std::size_t>(sy) * w + sx;
                    const std::size_t s2 = static_cast<std::size_t>(tsy2) * w + tsx2;
                    mrfCost += kSeamWeight * perceptualDistSq(lv.origF[s1], lv.origF[s2]);
                }
                const int nsx1 = nx + dx;
                const int nsy1 = ny + dy;
                const int nsx2 = nx + ndx;
                const int nsy2 = ny + ndy;
                if (nsx1 >= 0 && nsx1 < w && nsy1 >= 0 && nsy1 < h
                    && nsx2 >= 0 && nsx2 < w && nsy2 >= 0 && nsy2 < h) {
                    const std::size_t s1 = static_cast<std::size_t>(nsy1) * w + nsx1;
                    const std::size_t s2 = static_cast<std::size_t>(nsy2) * w + nsx2;
                    mrfCost += kSeamWeight * perceptualDistSq(lv.origF[s1], lv.origF[s2]);
                }
            }

            const float distTie = kDistTieWeight * static_cast<float>(dx * dx + dy * dy);
            const float prefixCost = mrfCost + distTie;
            if (prefixCost >= currentBest) {
                return prefixCost;
            }

            // 2) 外观补丁匹配代价（归一化至每像素加权均值，RGB + 亮度梯度，已知外部像素 3x 权重锚定结构）
            float dataSum = 0.0f;
            float weightSum = 0.0f;
            for (int oy = -P; oy <= P; ++oy) {
                const int nty = ty + oy;
                const int nsy = sy + oy;
                if (nty < 0 || nty >= h) {
                    continue;
                }
                const int tRow = nty * w;
                const int sRow = nsy * w;
                for (int ox = -P; ox <= P; ++ox) {
                    const int ntx = tx + ox;
                    if (ntx < 0 || ntx >= w) {
                        continue;
                    }
                    const std::size_t ti = static_cast<std::size_t>(tRow + ntx);
                    const bool tKnown = (lv.hole[ti] == 0);
                    if (tKnown && lv.knownValid[ti] == 0) {
                        continue;
                    }
                    const std::size_t si = static_cast<std::size_t>(sRow + (sx + ox));
                    const float cErr = perceptualDistSq(lv.work[ti], lv.origF[si]);
                    const float dgx = lv.workGrad[ti].x - lv.origGrad[si].x;
                    const float dgy = lv.workGrad[ti].y - lv.origGrad[si].y;
                    const float gErr = kGradWeight * (dgx * dgx + dgy * dgy);
                    const float wPix = tKnown ? 3.0f : 1.0f;
                    dataSum += (cErr + gErr) * wPix;
                    weightSum += wPix;
                }
            }
            const float dataCost = (weightSum > 0.0f) ? (dataSum / weightSum) : 0.0f;
            return prefixCost + dataCost;
        };

        const bool largeFinest = (l == 0 && holeCoords.size() > 35000U);
        const int outerRounds = largeFinest ? 2 : ((l == 0) ? 3 : 4);
        const int pmSweeps = largeFinest ? 2 : 3;
        const int maxSearchR = std::max(w, h);

        for (int round = 0; round < outerRounds; ++round) {
            for (const Coord2i& hc : holeCoords) {
                const std::size_t ti = static_cast<std::size_t>(hc.y) * w + hc.x;
                lv.cost[ti] = evaluateShiftCost(hc.x, hc.y, lv.offX[ti], lv.offY[ti], std::numeric_limits<float>::max());
            }

            for (int sweep = 0; sweep < pmSweeps; ++sweep) {
                const bool forward = ((sweep & 1) == 0);
                const int stepDir = forward ? -1 : 1;
                const std::size_t count = holeCoords.size();

                for (std::size_t k = 0; k < count; ++k) {
                    const Coord2i hc = forward ? holeCoords[k] : holeCoords[count - 1U - k];
                    const std::size_t ti = static_cast<std::size_t>(hc.y) * w + hc.x;
                    int bestDx = lv.offX[ti];
                    int bestDy = lv.offY[ti];
                    float bestCost = evaluateShiftCost(hc.x, hc.y, bestDx, bestDy, std::numeric_limits<float>::max());

                    auto tryShift = [&](int candDx, int candDy) {
                        if (candDx == bestDx && candDy == bestDy) {
                            return;
                        }
                        if (!isValidTargetShift(hc.x, hc.y, candDx, candDy)) {
                            return;
                        }
                        const float c = evaluateShiftCost(hc.x, hc.y, candDx, candDy, bestCost);
                        if (c < bestCost) {
                            bestCost = c;
                            bestDx = candDx;
                            bestDy = candDy;
                        }
                    };

                    // 1) 连贯偏移传播（与邻域保持完全相同的 (dx, dy) 以自然合并为大块无损纹理！）
                    const int nx = hc.x + stepDir;
                    if (nx >= 0 && nx < w) {
                        const std::size_t ni = static_cast<std::size_t>(hc.y) * w + nx;
                        if (lv.hole[ni] != 0) {
                            tryShift(lv.offX[ni], lv.offY[ni]);
                        }
                    }
                    const int ny = hc.y + stepDir;
                    if (ny >= 0 && ny < h) {
                        const std::size_t ni = static_cast<std::size_t>(ny) * w + hc.x;
                        if (lv.hole[ni] != 0) {
                            tryShift(lv.offX[ni], lv.offY[ni]);
                        }
                    }
                    // 同时检查另外两个方向邻居以加速连贯区域闭合
                    const int nx2 = hc.x - stepDir;
                    if (nx2 >= 0 && nx2 < w) {
                        const std::size_t ni = static_cast<std::size_t>(hc.y) * w + nx2;
                        if (lv.hole[ni] != 0) {
                            tryShift(lv.offX[ni], lv.offY[ni]);
                        }
                    }
                    const int ny2 = hc.y - stepDir;
                    if (ny2 >= 0 && ny2 < h) {
                        const std::size_t ni = static_cast<std::size_t>(ny2) * w + hc.x;
                        if (lv.hole[ni] != 0) {
                            tryShift(lv.offX[ni], lv.offY[ni]);
                        }
                    }

                    // 2) 指数收缩随机搜索（仅在较早扫程广泛探索，末轮重点做局部 1..8px 精细对齐）
                    const int startR = (l == 0 && round == outerRounds - 1 && sweep == pmSweeps - 1)
                        ? std::min(16, maxSearchR)
                        : maxSearchR;
                    for (int r = startR; r >= 1; r >>= 1) {
                        const int span = r * 2 + 1;
                        const int rdx = bestDx + rng.nextInt(span) - r;
                        const int rdy = bestDy + rng.nextInt(span) - r;
                        tryShift(rdx, rdy);
                    }

                    // 3) 全局种子/有效源探索
                    if (!seedShifts.empty()) {
                        const Coord2i& s = seedShifts[static_cast<std::size_t>(rng.nextInt(static_cast<int>(seedShifts.size())))];
                        tryShift(s.x, s.y);
                    } else if (round < outerRounds - 1) {
                        const Coord2i& pick = validSources[static_cast<std::size_t>(rng.nextInt(static_cast<int>(validSources.size())))];
                        tryShift(pick.x - hc.x, pick.y - hc.y);
                    }

                    lv.offX[ti] = bestDx;
                    lv.offY[ti] = bestDy;
                    lv.cost[ti] = bestCost;
                }
            }

            // 2-Pass Shift-Map 众数去噪：消除孤立的 1px 离散异偏移杂点，确保每块纹理干净整洁
            for (int cleanPass = 0; cleanPass < 2; ++cleanPass) {
                std::vector<int> nextX = lv.offX;
                std::vector<int> nextY = lv.offY;
                for (const Coord2i& hc : holeCoords) {
                    const std::size_t ti = static_cast<std::size_t>(hc.y) * w + hc.x;
                    Coord2i nShifts[4];
                    int nCnt = 0;
                    if (hc.x > 0 && lv.hole[ti - 1U] != 0) nShifts[nCnt++] = {lv.offX[ti - 1U], lv.offY[ti - 1U]};
                    if (hc.x + 1 < w && lv.hole[ti + 1U] != 0) nShifts[nCnt++] = {lv.offX[ti + 1U], lv.offY[ti + 1U]};
                    if (hc.y > 0 && lv.hole[ti - static_cast<std::size_t>(w)] != 0) {
                        nShifts[nCnt++] = {lv.offX[ti - static_cast<std::size_t>(w)], lv.offY[ti - static_cast<std::size_t>(w)]};
                    }
                    if (hc.y + 1 < h && lv.hole[ti + static_cast<std::size_t>(w)] != 0) {
                        nShifts[nCnt++] = {lv.offX[ti + static_cast<std::size_t>(w)], lv.offY[ti + static_cast<std::size_t>(w)]};
                    }
                    if (nCnt < 3) {
                        continue;
                    }
                    int majIdx = -1;
                    int majVotes = 0;
                    for (int a = 0; a < nCnt; ++a) {
                        int votes = 0;
                        for (int b = 0; b < nCnt; ++b) {
                            if (nShifts[a].x == nShifts[b].x && nShifts[a].y == nShifts[b].y) {
                                ++votes;
                            }
                        }
                        if (votes > majVotes) {
                            majVotes = votes;
                            majIdx = a;
                        }
                    }
                    if (majIdx >= 0 && majVotes >= 3
                        && (nShifts[majIdx].x != lv.offX[ti] || nShifts[majIdx].y != lv.offY[ti])
                        && isValidTargetShift(hc.x, hc.y, nShifts[majIdx].x, nShifts[majIdx].y)) {
                        nextX[ti] = nShifts[majIdx].x;
                        nextY[ti] = nShifts[majIdx].y;
                    }
                }
                lv.offX.swap(nextX);
                lv.offY.swap(nextY);
            }

            // 像素级无损更新 work（绝不做 49 补丁均值模糊！）
            copyShiftMapToWork();
        }
    }

    // 使用最细层连贯 Shift-Map 的精确散度场执行多重网格泊松无缝融合！
    solvePoissonFromShiftMap(
        poissonHierarchy,
        origF,
        harmonicBase,
        levels[0].offX,
        levels[0].offY,
        outU);
}

// =========================================================================
// 模式 2：近似匹配 (邻域环形最优平移 + 完整散度泊松无缝融合)
// =========================================================================

void runProximityMatch(
    int width,
    int height,
    const std::vector<PoissonGridLevel>& poissonHierarchy,
    const std::vector<std::uint8_t>& hole,
    const std::vector<std::uint8_t>& knownValid,
    const std::vector<Float4>& origF,
    const std::vector<Float4>& harmonicBase,
    std::vector<Float4>& outU)
{
    const std::size_t total = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);

    std::vector<Coord2i> holePixels;
    holePixels.reserve(total / 4U + 32U);
    int hx0 = width;
    int hy0 = height;
    int hx1 = -1;
    int hy1 = -1;

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (hole[static_cast<std::size_t>(y) * width + x] != 0) {
                holePixels.push_back(Coord2i{x, y});
                hx0 = std::min(hx0, x);
                hy0 = std::min(hy0, y);
                hx1 = std::max(hx1, x);
                hy1 = std::max(hy1, y);
            }
        }
    }
    if (holePixels.empty()) {
        outU = origF;
        return;
    }

    const int holeW = hx1 - hx0 + 1;
    const int holeH = hy1 - hy0 + 1;
    const int ringRadius = std::clamp(std::max(holeW, holeH) / 3, 4, 12);

    std::vector<int> distMap(total, -1);
    std::vector<Coord2i> queue;
    queue.reserve(total / 2U);
    for (const Coord2i& hp : holePixels) {
        distMap[static_cast<std::size_t>(hp.y) * width + hp.x] = 0;
        queue.push_back(hp);
    }

    std::vector<Coord2i> ringPixels;
    std::size_t qHead = 0;
    const int kDirs[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    while (qHead < queue.size()) {
        const Coord2i cur = queue[qHead++];
        const int curD = distMap[static_cast<std::size_t>(cur.y) * width + cur.x];
        if (curD >= ringRadius) {
            continue;
        }
        for (const auto& d : kDirs) {
            const int nx = cur.x + d[0];
            const int ny = cur.y + d[1];
            if (nx < 0 || nx >= width || ny < 0 || ny >= height) {
                continue;
            }
            const std::size_t ni = static_cast<std::size_t>(ny) * width + nx;
            if (distMap[ni] >= 0) {
                continue;
            }
            distMap[ni] = curD + 1;
            if (knownValid[ni] != 0) {
                ringPixels.push_back(Coord2i{nx, ny});
            }
            queue.push_back(Coord2i{nx, ny});
        }
    }

    if (ringPixels.empty()) {
        outU = harmonicBase;
        return;
    }

    std::vector<Coord2i> sampleRing;
    const std::size_t ringStride = std::max<std::size_t>(1U, ringPixels.size() / 220U);
    for (std::size_t i = 0; i < ringPixels.size(); i += ringStride) {
        sampleRing.push_back(ringPixels[i]);
    }

    std::vector<Coord2i> sampleHole;
    const std::size_t holeStride = std::max<std::size_t>(1U, holePixels.size() / 160U);
    for (std::size_t i = 0; i < holePixels.size(); i += holeStride) {
        sampleHole.push_back(holePixels[i]);
    }

    auto evaluateShift = [&](int dx, int dy, float& outCoverage) -> float {
        if (dx == 0 && dy == 0) {
            outCoverage = 0.0f;
            return std::numeric_limits<float>::max();
        }

        int validHoleCnt = 0;
        for (const Coord2i& hp : sampleHole) {
            const int sx = hp.x + dx;
            const int sy = hp.y + dy;
            if (sx >= 0 && sx < width && sy >= 0 && sy < height) {
                const std::size_t si = static_cast<std::size_t>(sy) * width + sx;
                if (hole[si] == 0 && knownValid[si] != 0) {
                    ++validHoleCnt;
                }
            }
        }
        outCoverage = static_cast<float>(validHoleCnt) / static_cast<float>(sampleHole.size());
        if (outCoverage < 0.55f) {
            return std::numeric_limits<float>::max();
        }

        float sumR = 0.0f, sumG = 0.0f, sumB = 0.0f;
        float sSumR = 0.0f, sSumG = 0.0f, sSumB = 0.0f;
        int matchedRing = 0;

        for (const Coord2i& rp : sampleRing) {
            const int sx = rp.x + dx;
            const int sy = rp.y + dy;
            if (sx < 0 || sx >= width || sy < 0 || sy >= height) {
                continue;
            }
            const std::size_t si = static_cast<std::size_t>(sy) * width + sx;
            if (hole[si] != 0 || knownValid[si] == 0) {
                continue;
            }
            const std::size_t ri = static_cast<std::size_t>(rp.y) * width + rp.x;
            sumR += origF[ri].c[0];
            sumG += origF[ri].c[1];
            sumB += origF[ri].c[2];
            sSumR += origF[si].c[0];
            sSumG += origF[si].c[1];
            sSumB += origF[si].c[2];
            ++matchedRing;
        }

        if (matchedRing < std::max(4, static_cast<int>(sampleRing.size()) / 5)) {
            return std::numeric_limits<float>::max();
        }

        const float invN = 1.0f / static_cast<float>(matchedRing);
        const float dmr = (sumR - sSumR) * invN;
        const float dmg = (sumG - sSumG) * invN;
        const float dmb = (sumB - sSumB) * invN;

        float varSsd = 0.0f;
        for (const Coord2i& rp : sampleRing) {
            const int sx = rp.x + dx;
            const int sy = rp.y + dy;
            if (sx < 0 || sx >= width || sy < 0 || sy >= height) {
                continue;
            }
            const std::size_t si = static_cast<std::size_t>(sy) * width + sx;
            if (hole[si] != 0 || knownValid[si] == 0) {
                continue;
            }
            const std::size_t ri = static_cast<std::size_t>(rp.y) * width + rp.x;
            const float dr = (origF[ri].c[0] - origF[si].c[0]) - dmr;
            const float dg = (origF[ri].c[1] - origF[si].c[1]) - dmg;
            const float db = (origF[ri].c[2] - origF[si].c[2]) - dmb;
            varSsd += 2.0f * dr * dr + 4.0f * dg * dg + 3.0f * db * db;
        }

        const float meanDiffSq = 2.0f * dmr * dmr + 4.0f * dmg * dmg + 3.0f * dmb * dmb;
        const float baseScore = varSsd * invN + 0.35f * meanDiffSq;
        const float overlapPenalty = (1.0f - outCoverage) * 80000.0f;
        const float distFactor = 1.0f + 0.002f * std::hypot(static_cast<float>(dx), static_cast<float>(dy));
        return (baseScore + overlapPenalty) * distFactor;
    };

    const int searchMaxX = std::min(width - 1, holeW + 112);
    const int searchMaxY = std::min(height - 1, holeH + 112);
    const int coarseStep = (std::max(searchMaxX, searchMaxY) > 64) ? 3 : 2;

    struct ShiftCandidate {
        int dx = 0;
        int dy = 0;
        float score = std::numeric_limits<float>::max();
    };
    std::array<ShiftCandidate, 6> topCandidates;

    auto pushCandidate = [&](int dx, int dy, float score) {
        if (score >= topCandidates.back().score) {
            return;
        }
        topCandidates.back() = ShiftCandidate{dx, dy, score};
        for (int i = static_cast<int>(topCandidates.size()) - 1; i > 0; --i) {
            if (topCandidates[static_cast<std::size_t>(i)].score < topCandidates[static_cast<std::size_t>(i - 1)].score) {
                std::swap(topCandidates[static_cast<std::size_t>(i)], topCandidates[static_cast<std::size_t>(i - 1)]);
            }
        }
    };

    for (int dy = -searchMaxY; dy <= searchMaxY; dy += coarseStep) {
        for (int dx = -searchMaxX; dx <= searchMaxX; dx += coarseStep) {
            float cov = 0.0f;
            const float score = evaluateShift(dx, dy, cov);
            if (score < std::numeric_limits<float>::max()) {
                pushCandidate(dx, dy, score);
            }
        }
    }

    int bestDx = 0;
    int bestDy = 0;
    float bestScore = std::numeric_limits<float>::max();

    for (const ShiftCandidate& cand : topCandidates) {
        if (cand.score >= std::numeric_limits<float>::max()) {
            continue;
        }
        for (int oy = -coarseStep; oy <= coarseStep; ++oy) {
            for (int ox = -coarseStep; ox <= coarseStep; ++ox) {
                const int dx = cand.dx + ox;
                const int dy = cand.dy + oy;
                float cov = 0.0f;
                const float score = evaluateShift(dx, dy, cov);
                if (score < bestScore) {
                    bestScore = score;
                    bestDx = dx;
                    bestDy = dy;
                }
            }
        }
    }

    if (bestScore >= std::numeric_limits<float>::max()) {
        outU = harmonicBase;
        return;
    }

    std::vector<int> offX(total, bestDx);
    std::vector<int> offY(total, bestDy);
    solvePoissonFromShiftMap(poissonHierarchy, origF, harmonicBase, offX, offY, outU);
}

// =========================================================================
// 模式 3：创建纹理 (调和光照基底 + 高频纸纹合成)
// =========================================================================

void runCreateTexture(
    int width,
    int height,
    const std::vector<std::uint8_t>& hole,
    const std::vector<std::uint8_t>& knownValid,
    const std::vector<Float4>& origF,
    const std::vector<Float4>& harmonicBase,
    std::vector<Float4>& outU)
{
    const std::size_t total = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);

    std::vector<Float4> residual(total);
    double energySum = 0.0;
    int validCount = 0;

    for (int y = 0; y < height; ++y) {
        const int y0 = std::max(0, y - 2);
        const int y1 = std::min(height - 1, y + 2);
        for (int x = 0; x < width; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * width + x;
            if (hole[idx] != 0 || knownValid[idx] == 0) {
                continue;
            }
            const int x0 = std::max(0, x - 2);
            const int x1 = std::min(width - 1, x + 2);
            float avg[3] = {0.0f, 0.0f, 0.0f};
            int cnt = 0;
            for (int ny = y0; ny <= y1; ++ny) {
                const std::size_t rowOff = static_cast<std::size_t>(ny) * width;
                for (int nx = x0; nx <= x1; ++nx) {
                    const std::size_t ni = rowOff + nx;
                    if (hole[ni] == 0 && knownValid[ni] != 0) {
                        avg[0] += origF[ni].c[0];
                        avg[1] += origF[ni].c[1];
                        avg[2] += origF[ni].c[2];
                        ++cnt;
                    }
                }
            }
            if (cnt > 0) {
                const float inv = 1.0f / static_cast<float>(cnt);
                for (int c = 0; c < 3; ++c) {
                    const float res = origF[idx].c[c] - avg[c] * inv;
                    residual[idx].c[c] = res;
                    energySum += static_cast<double>(res) * static_cast<double>(res);
                }
                ++validCount;
            }
        }
    }

    outU = origF;
    for (std::size_t i = 0; i < total; ++i) {
        if (hole[i] != 0) {
            outU[i].c[0] = std::clamp(harmonicBase[i].c[0], 0.0f, 255.0f);
            outU[i].c[1] = std::clamp(harmonicBase[i].c[1], 0.0f, 255.0f);
            outU[i].c[2] = std::clamp(harmonicBase[i].c[2], 0.0f, 255.0f);
            outU[i].c[3] = std::clamp(harmonicBase[i].c[3], 0.0f, 255.0f);
        }
    }

    if (validCount == 0 || std::sqrt(energySum / static_cast<double>(validCount * 3)) < 0.25) {
        return;
    }

    std::vector<std::uint8_t> badMap(total, 0);
    for (std::size_t i = 0; i < total; ++i) {
        badMap[i] = (hole[i] != 0 || knownValid[i] == 0) ? 1 : 0;
    }
    IntegralMap badIntegral;
    badIntegral.build(width, height, badMap);

    int tileSize = 16;
    std::vector<Coord2i> donorTiles;
    while (tileSize >= 4) {
        donorTiles.clear();
        if (width >= tileSize && height >= tileSize) {
            for (int y = 0; y <= height - tileSize; ++y) {
                for (int x = 0; x <= width - tileSize; ++x) {
                    if (badIntegral.rectSum(x, y, x + tileSize - 1, y + tileSize - 1) == 0) {
                        donorTiles.push_back(Coord2i{x, y});
                    }
                }
            }
        }
        if (!donorTiles.empty()) {
            break;
        }
        tileSize /= 2;
    }

    if (donorTiles.empty()) {
        return;
    }

    const int halfTile = std::max(1, tileSize / 2);
    std::vector<float> win1D(static_cast<std::size_t>(tileSize));
    constexpr float kPi = 3.14159265358979323846f;
    for (int i = 0; i < tileSize; ++i) {
        const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(tileSize);
        win1D[static_cast<std::size_t>(i)] = 0.5f - 0.5f * std::cos(2.0f * kPi * t);
    }

    std::vector<Float4> texSum(total);
    std::vector<float> texWeight(total, 0.0f);
    XorShift32 rng(0xA341316CU ^ static_cast<std::uint32_t>(width * 19349663) ^ static_cast<std::uint32_t>(height * 83492791));

    for (int by = -halfTile; by < height; by += halfTile) {
        for (int bx = -halfTile; bx < width; bx += halfTile) {
            bool overlapsHole = false;
            const int y0 = std::max(0, by);
            const int y1 = std::min(height - 1, by + tileSize - 1);
            const int x0 = std::max(0, bx);
            const int x1 = std::min(width - 1, bx + tileSize - 1);
            for (int y = y0; y <= y1 && !overlapsHole; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    if (hole[static_cast<std::size_t>(y) * width + x] != 0) {
                        overlapsHole = true;
                        break;
                    }
                }
            }
            if (!overlapsHole) {
                continue;
            }

            const Coord2i donor = donorTiles[static_cast<std::size_t>(rng.nextInt(static_cast<int>(donorTiles.size())))];
            const bool flipX = (rng.nextU32() & 1U) != 0U;
            const bool flipY = (rng.nextU32() & 2U) != 0U;

            for (int ly = 0; ly < tileSize; ++ly) {
                const int dy = by + ly;
                if (dy < 0 || dy >= height) {
                    continue;
                }
                const int sy = donor.y + (flipY ? (tileSize - 1 - ly) : ly);
                const float wy = win1D[static_cast<std::size_t>(ly)];

                for (int lx = 0; lx < tileSize; ++lx) {
                    const int dx = bx + lx;
                    if (dx < 0 || dx >= width) {
                        continue;
                    }
                    const std::size_t di = static_cast<std::size_t>(dy) * width + dx;
                    if (hole[di] == 0) {
                        continue;
                    }
                    const int sx = donor.x + (flipX ? (tileSize - 1 - lx) : lx);
                    const std::size_t si = static_cast<std::size_t>(sy) * width + sx;
                    const float w = wy * win1D[static_cast<std::size_t>(lx)];

                    texSum[di].c[0] += residual[si].c[0] * w;
                    texSum[di].c[1] += residual[si].c[1] * w;
                    texSum[di].c[2] += residual[si].c[2] * w;
                    texWeight[di] += w;
                }
            }
        }
    }

    for (std::size_t i = 0; i < total; ++i) {
        if (hole[i] != 0 && texWeight[i] > 1e-6f) {
            const float invW = 1.0f / texWeight[i];
            outU[i].c[0] = std::clamp(harmonicBase[i].c[0] + texSum[i].c[0] * invW, 0.0f, 255.0f);
            outU[i].c[1] = std::clamp(harmonicBase[i].c[1] + texSum[i].c[1] * invW, 0.0f, 255.0f);
            outU[i].c[2] = std::clamp(harmonicBase[i].c[2] + texSum[i].c[2] * invW, 0.0f, 255.0f);
            outU[i].c[3] = std::clamp(harmonicBase[i].c[3], 0.0f, 255.0f);
        }
    }
}

} // namespace

bool applySpotHealingRoi(
    const std::uint8_t* srcContextRgba8Premul,
    const std::uint8_t* dstBaseRgba8Premul,
    const std::uint8_t* strokeMaskAlpha8,
    const std::uint8_t* selectionMaskAlpha8,
    int width,
    int height,
    const SpotHealingParams& params,
    std::uint8_t* dstOutRgba8Premul)
{
    if (!srcContextRgba8Premul || !dstBaseRgba8Premul || !strokeMaskAlpha8 || !dstOutRgba8Premul
        || width <= 0 || height <= 0) {
        return false;
    }

    const float opacity01 = std::clamp(params.opacity01, 0.0f, 1.0f);
    if (opacity01 <= 0.0f) {
        return false;
    }

    const std::size_t total = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);

    // 1) 结合活动选区计算有效笔触遮罩
    std::vector<std::uint8_t> effMask(total, 0);
    std::uint8_t maxMask = 0;
    for (std::size_t i = 0; i < total; ++i) {
        std::uint8_t m = strokeMaskAlpha8[i];
        if (selectionMaskAlpha8 != nullptr && m > 0) {
            m = static_cast<std::uint8_t>((static_cast<std::uint32_t>(m) * selectionMaskAlpha8[i] + 127U) / 255U);
        }
        effMask[i] = m;
        if (m > maxMask) {
            maxMask = m;
        }
    }
    if (maxMask == 0) {
        return false;
    }

    // 2) 定义待修复空洞 Ω（确保柔边笔刷羽化圈内的污点残色也被纳入空洞，防止污染泊松边界）
    const std::uint8_t holeThreshold = (maxMask >= 16) ? 16 : 1;
    std::vector<std::uint8_t> rawHole(total, 0);
    for (std::size_t i = 0; i < total; ++i) {
        rawHole[i] = (effMask[i] >= holeThreshold) ? 1 : 0;
    }

    std::vector<std::uint8_t> hole = rawHole;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * width + x;
            if (hole[idx] != 0 || effMask[idx] == 0) {
                continue;
            }
            if ((x > 0 && rawHole[idx - 1U] != 0)
                || (x + 1 < width && rawHole[idx + 1U] != 0)
                || (y > 0 && rawHole[idx - static_cast<std::size_t>(width)] != 0)
                || (y + 1 < height && rawHole[idx + static_cast<std::size_t>(width)] != 0)) {
                hole[idx] = 1;
            }
        }
    }

    // 3) 预乘 RGBA8 -> 直通浮点 [0..255]，并统计外部有效已知源像素
    // 与 Photoshop 一致：存在活动选区时优先仅在选区内部取样与施加泊松边界（防止选区外墨边渗入）
    std::vector<Float4> origF(total);
    std::vector<std::uint8_t> knownValid(total, 0);
    std::size_t validKnownCount = 0;

    for (std::size_t i = 0; i < total; ++i) {
        const std::uint8_t* p = srcContextRgba8Premul + i * 4U;
        const std::uint8_t a = p[3];
        if (a > 0) {
            const float invA = 255.0f / static_cast<float>(a);
            origF[i].c[0] = std::min(255.0f, static_cast<float>(p[0]) * invA);
            origF[i].c[1] = std::min(255.0f, static_cast<float>(p[1]) * invA);
            origF[i].c[2] = std::min(255.0f, static_cast<float>(p[2]) * invA);
            origF[i].c[3] = static_cast<float>(a);
        }
        const bool inSel = (selectionMaskAlpha8 == nullptr || selectionMaskAlpha8[i] >= 128);
        if (hole[i] == 0 && a > 8 && inSel) {
            knownValid[i] = 1;
            ++validKnownCount;
        }
    }

    if (validKnownCount == 0 && selectionMaskAlpha8 != nullptr) {
        for (std::size_t i = 0; i < total; ++i) {
            if (hole[i] == 0 && srcContextRgba8Premul[i * 4U + 3U] > 8) {
                knownValid[i] = 1;
                ++validKnownCount;
            }
        }
    }

    if (validKnownCount == 0) {
        return false;
    }

    // 4) 构建多重网格泊松层次结构并求解平滑调和基底（用于 Alpha 平滑与兜底）
    const std::vector<PoissonGridLevel> poissonHierarchy = buildPoissonHierarchy(width, height, hole, knownValid);
    std::vector<Float4> harmonicBase;
    solveHarmonicFill(poissonHierarchy, origF, harmonicBase);

    // 5) 按所选 Photoshop 修复模式执行重建
    std::vector<Float4> healedU;
    switch (params.mode) {
    case SpotHealingMode::ContentAware:
        runContentAwareShiftMap(width, height, poissonHierarchy, hole, knownValid, origF, harmonicBase, healedU);
        break;
    case SpotHealingMode::ProximityMatch:
        runProximityMatch(width, height, poissonHierarchy, hole, knownValid, origF, harmonicBase, healedU);
        break;
    case SpotHealingMode::CreateTexture:
        runCreateTexture(width, height, hole, knownValid, origF, harmonicBase, healedU);
        break;
    }

    // 6) 按 PS 污点修复笔触合成曲线输出至目标图层：
    // 因为泊松方程已在空洞边缘 ∂Ω 达成零色差无缝收敛，故空洞主体区域以 100% 锐利替换（杜绝柔边半透明叠在旧污点上产生灰雾糊圈），
    // 仅在笔触最外围柔边细环与羽化选区上执行平滑抗锯齿过渡！
    std::memcpy(dstOutRgba8Premul, dstBaseRgba8Premul, total * 4U);

    bool anyModified = false;
    for (std::size_t i = 0; i < total; ++i) {
        const std::uint8_t rawStroke = strokeMaskAlpha8[i];
        if (rawStroke == 0) {
            continue;
        }
        const float sel01 = (selectionMaskAlpha8 != nullptr)
            ? (static_cast<float>(selectionMaskAlpha8[i]) / 255.0f)
            : 1.0f;
        if (sel01 <= 1e-5f) {
            continue;
        }

        // 笔触主体 (rawStroke >= 64) 全强度替换，最外围细环 [1..63] 三次平滑抗锯齿过渡
        float strokeComp01 = 1.0f;
        if (rawStroke < 64) {
            const float t = static_cast<float>(rawStroke) / 64.0f;
            strokeComp01 = t * t * (3.0f - 2.0f * t);
        }

        const float effOp = strokeComp01 * sel01 * opacity01;
        if (effOp <= 1e-5f) {
            continue;
        }

        const Float4& u = healedU[i];
        const float a01 = std::clamp(u.c[3] / 255.0f, 0.0f, 1.0f);
        std::uint8_t srcPremul[4] = {
            static_cast<std::uint8_t>(std::clamp(std::lround(u.c[0] * a01), 0L, 255L)),
            static_cast<std::uint8_t>(std::clamp(std::lround(u.c[1] * a01), 0L, 255L)),
            static_cast<std::uint8_t>(std::clamp(std::lround(u.c[2] * a01), 0L, 255L)),
            static_cast<std::uint8_t>(std::clamp(std::lround(u.c[3]), 0L, 255L)),
        };

        std::uint8_t* dstPx = dstOutRgba8Premul + i * 4U;
        const std::uint8_t before[4] = {dstPx[0], dstPx[1], dstPx[2], dstPx[3]};
        blendRgba8PremulRow(dstPx, srcPremul, 1U, effOp, params.blendMode);

        if (dstPx[0] != before[0] || dstPx[1] != before[1] || dstPx[2] != before[2] || dstPx[3] != before[3]) {
            anyModified = true;
        }
    }

    return anyModified;
}

bool resizeRgba8Premul(
    const std::uint8_t* srcRgba8Premul,
    int srcWidth,
    int srcHeight,
    int srcStrideBytes,
    int dstWidth,
    int dstHeight,
    std::uint8_t* dstRgba8Premul,
    int dstStrideBytes)
{
    if (!srcRgba8Premul || !dstRgba8Premul
        || srcWidth <= 0 || srcHeight <= 0 || srcStrideBytes < srcWidth * 4
        || dstWidth <= 0 || dstHeight <= 0 || dstStrideBytes < dstWidth * 4) {
        return false;
    }

    if (srcWidth == dstWidth && srcHeight == dstHeight) {
        for (int y = 0; y < srcHeight; ++y) {
            std::memcpy(
                dstRgba8Premul + static_cast<std::ptrdiff_t>(y) * dstStrideBytes,
                srcRgba8Premul + static_cast<std::ptrdiff_t>(y) * srcStrideBytes,
                static_cast<std::size_t>(srcWidth) * 4U);
        }
        return true;
    }

    const cv::Mat srcMat(
        srcHeight,
        srcWidth,
        CV_8UC4,
        const_cast<std::uint8_t*>(srcRgba8Premul),
        static_cast<std::size_t>(srcStrideBytes));
    cv::Mat dstMat(
        dstHeight,
        dstWidth,
        CV_8UC4,
        dstRgba8Premul,
        static_cast<std::size_t>(dstStrideBytes));

    const std::int64_t srcArea = static_cast<std::int64_t>(srcWidth) * static_cast<std::int64_t>(srcHeight);
    const std::int64_t dstArea = static_cast<std::int64_t>(dstWidth) * static_cast<std::int64_t>(dstHeight);
    const int interp = (dstArea < srcArea) ? cv::INTER_AREA : cv::INTER_LANCZOS4;
    cv::resize(srcMat, dstMat, cv::Size(dstWidth, dstHeight), 0.0, 0.0, interp);

    // 预乘 RGBA8 合法性保护（Lanczos4 偶发轻微过冲可能导致通道略大于 Alpha）
    for (int y = 0; y < dstHeight; ++y) {
        std::uint8_t* row = dstRgba8Premul + static_cast<std::ptrdiff_t>(y) * dstStrideBytes;
        for (int x = 0; x < dstWidth; ++x) {
            const std::uint8_t a = row[x * 4 + 3];
            if (row[x * 4 + 0] > a) row[x * 4 + 0] = a;
            if (row[x * 4 + 1] > a) row[x * 4 + 1] = a;
            if (row[x * 4 + 2] > a) row[x * 4 + 2] = a;
        }
    }
    return true;
}

bool alignAiRestoredRoi(
    const std::uint8_t* origContextRgba8Premul,
    const std::uint8_t* aiRestoredRgba8Premul,
    const std::uint8_t* paintedMaskAlpha8,
    int width,
    int height,
    std::uint8_t* alignedOutRgba8Premul,
    double* outShiftX,
    double* outShiftY)
{
    if (outShiftX) *outShiftX = 0.0;
    if (outShiftY) *outShiftY = 0.0;

    if (!origContextRgba8Premul || !aiRestoredRgba8Premul || !paintedMaskAlpha8
        || !alignedOutRgba8Premul || width <= 0 || height <= 0) {
        return false;
    }

    const std::size_t totalBytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U;
    if (alignedOutRgba8Premul != aiRestoredRgba8Premul) {
        std::memcpy(alignedOutRgba8Premul, aiRestoredRgba8Premul, totalBytes);
    }

    if (width < 48 || height < 48) {
        return false;
    }

    // 1) 构建有效未涂抹区域掩码（远离涂抹区边界，避免 AI 修改内容干扰配准）
    cv::Mat origGray(height, width, CV_32FC1);
    cv::Mat aiGray(height, width, CV_32FC1);
    cv::Mat holeBin(height, width, CV_8UC1, cv::Scalar(0));
    cv::Mat opaqueBin(height, width, CV_8UC1, cv::Scalar(0));

    for (int y = 0; y < height; ++y) {
        float* oRow = origGray.ptr<float>(y);
        float* aRow = aiGray.ptr<float>(y);
        std::uint8_t* hRow = holeBin.ptr<std::uint8_t>(y);
        std::uint8_t* qRow = opaqueBin.ptr<std::uint8_t>(y);
        const std::size_t base = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
        for (int x = 0; x < width; ++x) {
            const std::uint8_t* op = origContextRgba8Premul + (base + static_cast<std::size_t>(x)) * 4U;
            const std::uint8_t* ap = aiRestoredRgba8Premul + (base + static_cast<std::size_t>(x)) * 4U;
            const std::uint8_t oa = op[3];
            const std::uint8_t aa = ap[3];
            if (oa > 0) {
                const float inv = 255.0f / static_cast<float>(oa);
                const float r = std::min(255.0f, static_cast<float>(op[0]) * inv);
                const float g = std::min(255.0f, static_cast<float>(op[1]) * inv);
                const float b = std::min(255.0f, static_cast<float>(op[2]) * inv);
                oRow[x] = 0.299f * r + 0.587f * g + 0.114f * b;
            } else {
                oRow[x] = 0.0f;
            }
            if (aa > 0) {
                const float inv = 255.0f / static_cast<float>(aa);
                const float r = std::min(255.0f, static_cast<float>(ap[0]) * inv);
                const float g = std::min(255.0f, static_cast<float>(ap[1]) * inv);
                const float b = std::min(255.0f, static_cast<float>(ap[2]) * inv);
                aRow[x] = 0.299f * r + 0.587f * g + 0.114f * b;
            } else {
                aRow[x] = 0.0f;
            }
            if (paintedMaskAlpha8[base + static_cast<std::size_t>(x)] >= 16) {
                hRow[x] = 255;
            }
            if (oa >= 200 && aa >= 200) {
                qRow[x] = 255;
            }
        }
    }

    const int dilateRad = std::clamp(std::min(width, height) / 48, 3, 14);
    const cv::Mat dilateKernel = cv::getStructuringElement(
        cv::MORPH_ELLIPSE, cv::Size(dilateRad * 2 + 1, dilateRad * 2 + 1));
    cv::Mat holeDilated;
    cv::dilate(holeBin, holeDilated, dilateKernel);

    cv::Mat validMask(height, width, CV_8UC1, cv::Scalar(0));
    const int borderMargin = std::clamp(std::min(width, height) / 40, 3, 12);
    for (int y = borderMargin; y < height - borderMargin; ++y) {
        const std::uint8_t* hRow = holeDilated.ptr<std::uint8_t>(y);
        const std::uint8_t* qRow = opaqueBin.ptr<std::uint8_t>(y);
        std::uint8_t* vRow = validMask.ptr<std::uint8_t>(y);
        for (int x = borderMargin; x < width - borderMargin; ++x) {
            if (hRow[x] == 0 && qRow[x] != 0) {
                vRow[x] = 255;
            }
        }
    }

    const int validCount = cv::countNonZero(validMask);
    const int totalPixels = width * height;
    if (validCount < std::max(768, totalPixels / 6)) {
        return false;
    }

    // 2) 缩放到 <= 768px 工作尺寸执行高通粗搜与蒙版邻域加权高斯牛顿亚像素配准
    const int maxSide = std::max(width, height);
    const double workScale = (maxSide > 768) ? (768.0 / static_cast<double>(maxSide)) : 1.0;
    const int workW = std::max(32, static_cast<int>(std::lround(static_cast<double>(width) * workScale)));
    const int workH = std::max(32, static_cast<int>(std::lround(static_cast<double>(height) * workScale)));
    const double sxToFull = static_cast<double>(width) / static_cast<double>(workW);
    const double syToFull = static_cast<double>(height) / static_cast<double>(workH);

    cv::Mat oWork, aWork, vWork, hWork;
    if (workW == width && workH == height) {
        oWork = origGray;
        aWork = aiGray;
        vWork = validMask;
        hWork = holeDilated;
    } else {
        cv::resize(origGray, oWork, cv::Size(workW, workH), 0.0, 0.0, cv::INTER_AREA);
        cv::resize(aiGray, aWork, cv::Size(workW, workH), 0.0, 0.0, cv::INTER_AREA);
        cv::resize(validMask, vWork, cv::Size(workW, workH), 0.0, 0.0, cv::INTER_NEAREST);
        cv::resize(holeDilated, hWork, cv::Size(workW, workH), 0.0, 0.0, cv::INTER_NEAREST);
    }

    // 构建蒙版邻域距离权重图：距离蒙版外围越近权重越高（最高 3x），优先确保蒙版交界处墨线严丝合缝
    cv::Mat invHoleWork(workH, workW, CV_8UC1);
    for (int y = 0; y < workH; ++y) {
        const std::uint8_t* hr = hWork.ptr<std::uint8_t>(y);
        std::uint8_t* ir = invHoleWork.ptr<std::uint8_t>(y);
        for (int x = 0; x < workW; ++x) {
            ir[x] = (hr[x] == 0) ? 255 : 0;
        }
    }
    cv::Mat distFromHole;
    cv::distanceTransform(invHoleWork, distFromHole, cv::DIST_L2, 3);
    const float ringSpanWork = std::clamp(static_cast<float>(std::min(workW, workH)) * 0.22f, 24.0f, 128.0f);
    cv::Mat spatialWeight(workH, workW, CV_32FC1, cv::Scalar(1.0f));
    for (int y = 0; y < workH; ++y) {
        const float* dr = distFromHole.ptr<float>(y);
        float* wr = spatialWeight.ptr<float>(y);
        for (int x = 0; x < workW; ++x) {
            const float d = dr[x];
            if (d < ringSpanWork) {
                const float t = 1.0f - (d / ringSpanWork);
                wr[x] = 1.0f + 2.0f * t * t;
            }
        }
    }

    cv::Scalar oMean, oStd, aMean, aStd;
    cv::meanStdDev(oWork, oMean, oStd, vWork);
    cv::meanStdDev(aWork, aMean, aStd, vWork);
    if (oStd[0] < 4.0 || aStd[0] < 4.0) {
        return false; // 平坦纯色区域无需配准
    }

    // 提取零均值高通纹理特征，屏蔽整体色温/亮度漂移对配准的干扰
    cv::Mat oBlur, aBlur;
    cv::GaussianBlur(oWork, oBlur, cv::Size(0, 0), 3.0);
    cv::GaussianBlur(aWork, aBlur, cv::Size(0, 0), 3.0);
    cv::Mat oHp = oWork - oBlur;
    cv::Mat aHp = aWork - aBlur;

    cv::Mat vFloat;
    vWork.convertTo(vFloat, CV_32FC1, 1.0 / 255.0);
    cv::Mat vSoft;
    cv::GaussianBlur(vFloat, vSoft, cv::Size(0, 0), 2.0);

    cv::Mat oMasked = oHp.mul(vSoft);
    cv::Mat aMasked = aHp.mul(vSoft);

    cv::Mat hann;
    cv::createHanningWindow(hann, cv::Size(workW, workH), CV_32F);
    double pcResponse = 0.0;
    const cv::Point2d pcShift = cv::phaseCorrelate(aMasked, oMasked, hann, &pcResponse);

    // 评估任意 2x3 仿射映射在有效未涂抹区的高通邻域加权 MAE 与归一化互相关 NCC
    struct AlignScore {
        double mae = 1e9;
        double ncc = -1.0;
    };
    auto evalWarp = [&](double tx, double ty, double dScaleX, double dScaleY, int stride = 1) -> AlignScore {
        const double cx = static_cast<double>(workW) * 0.5;
        const double cy = static_cast<double>(workH) * 0.5;
        const double invSx = 1.0 / (1.0 + dScaleX);
        const double invSy = 1.0 / (1.0 + dScaleY);

        double sumAbs = 0.0;
        double sumW = 0.0;
        double dot = 0.0;
        double normO = 0.0;
        double normA = 0.0;
        int cnt = 0;

        for (int y = 2; y < workH - 2; y += stride) {
            const std::uint8_t* vRow = vWork.ptr<std::uint8_t>(y);
            const float* oRow = oHp.ptr<float>(y);
            const float* wRow = spatialWeight.ptr<float>(y);
            for (int x = 2; x < workW - 2; x += stride) {
                if (vRow[x] == 0) {
                    continue;
                }
                const double sx = (static_cast<double>(x) - tx - cx) * invSx + cx;
                const double sy = (static_cast<double>(y) - ty - cy) * invSy + cy;
                const int ix = static_cast<int>(std::floor(sx));
                const int iy = static_cast<int>(std::floor(sy));
                if (ix < 0 || iy < 0 || ix + 1 >= workW || iy + 1 >= workH) {
                    continue;
                }
                const float fx = static_cast<float>(sx - static_cast<double>(ix));
                const float fy = static_cast<float>(sy - static_cast<double>(iy));
                const float* r0 = aHp.ptr<float>(iy);
                const float* r1 = aHp.ptr<float>(iy + 1);
                const float av = (r0[ix] * (1.0f - fx) + r0[ix + 1] * fx) * (1.0f - fy)
                    + (r1[ix] * (1.0f - fx) + r1[ix + 1] * fx) * fy;
                const float ov = oRow[x];
                const double sw = static_cast<double>(wRow[x]);
                sumAbs += sw * std::abs(static_cast<double>(ov - av));
                sumW += sw;
                dot += sw * static_cast<double>(ov) * static_cast<double>(av);
                normO += sw * static_cast<double>(ov) * static_cast<double>(ov);
                normA += sw * static_cast<double>(av) * static_cast<double>(av);
                ++cnt;
            }
        }
        AlignScore sc;
        if (cnt > 128 && sumW > 1e-6 && normO > 1e-6 && normA > 1e-6) {
            sc.mae = sumAbs / sumW;
            sc.ncc = dot / std::sqrt(normO * normA);
        }
        return sc;
    };

    const AlignScore baseScore = evalWarp(0.0, 0.0, 0.0, 0.0, 1);
    const double maxShiftFull = std::min(18.0, static_cast<double>(std::min(width, height)) * 0.06);
    const double maxShiftWorkX = maxShiftFull / sxToFull;
    const double maxShiftWorkY = maxShiftFull / syToFull;

    // 校验相位相关候选并叠加轻量粗网格搜索（彻底规避大洞口掩码在 phaseCorrelate 中导致的 (0,0) 自相关假峰）
    double bestTx = 0.0;
    double bestTy = 0.0;
    AlignScore bestScore = baseScore;
    if (pcResponse >= 0.05) {
        const std::array<cv::Point2d, 2> candidates = {pcShift, cv::Point2d(-pcShift.x, -pcShift.y)};
        for (const cv::Point2d& cand : candidates) {
            if (std::abs(cand.x) <= maxShiftWorkX && std::abs(cand.y) <= maxShiftWorkY) {
                const AlignScore sc = evalWarp(cand.x, cand.y, 0.0, 0.0, 1);
                if (sc.mae < bestScore.mae && sc.ncc >= bestScore.ncc) {
                    bestScore = sc;
                    bestTx = cand.x;
                    bestTy = cand.y;
                }
            }
        }
    }

    const int coarseMaxX = std::min(8, static_cast<int>(std::floor(maxShiftWorkX)));
    const int coarseMaxY = std::min(8, static_cast<int>(std::floor(maxShiftWorkY)));
    const int coarseStride = (std::max(workW, workH) > 384) ? 3 : 2;
    double coarseBestTx = bestTx;
    double coarseBestTy = bestTy;
    AlignScore coarseBest = evalWarp(bestTx, bestTy, 0.0, 0.0, coarseStride);
    for (int cy = -coarseMaxY; cy <= coarseMaxY; cy += 2) {
        for (int cx = -coarseMaxX; cx <= coarseMaxX; cx += 2) {
            if (cx == 0 && cy == 0) {
                continue;
            }
            const AlignScore sc = evalWarp(static_cast<double>(cx), static_cast<double>(cy), 0.0, 0.0, coarseStride);
            if (sc.mae < coarseBest.mae && sc.ncc > coarseBest.ncc) {
                coarseBest = sc;
                coarseBestTx = static_cast<double>(cx);
                coarseBestTy = static_cast<double>(cy);
            }
        }
    }
    if (coarseBestTx != bestTx || coarseBestTy != bestTy) {
        const AlignScore fullCheck = evalWarp(coarseBestTx, coarseBestTy, 0.0, 0.0, 1);
        if (fullCheck.mae < bestScore.mae && fullCheck.ncc >= bestScore.ncc) {
            bestScore = fullCheck;
            bestTx = coarseBestTx;
            bestTy = coarseBestTy;
        }
    }

    // 3) 掩码高斯牛顿亚像素精化（4 自由度：tx, ty, dScaleX, dScaleY，带 Huber 鲁棒加权）
    cv::Mat gradX, gradY;
    cv::Sobel(aHp, gradX, CV_32FC1, 1, 0, 3, 0.125);
    cv::Sobel(aHp, gradY, CV_32FC1, 0, 1, 3, 0.125);

    auto refineParams = [&](double initTx, double initTy, bool optimizeScale,
                            double& outTx, double& outTy, double& outDsx, double& outDsy) {
        double tx = initTx;
        double ty = initTy;
        double dsx = 0.0;
        double dsy = 0.0;
        const double cx = static_cast<double>(workW) * 0.5;
        const double cy = static_cast<double>(workH) * 0.5;
        const int dof = optimizeScale ? 4 : 2;
        constexpr double kHuberDelta = 12.0;

        for (int iter = 0; iter < 10; ++iter) {
            cv::Mat H = cv::Mat::zeros(dof, dof, CV_64FC1);
            cv::Mat b = cv::Mat::zeros(dof, 1, CV_64FC1);
            const double invSx = 1.0 / (1.0 + dsx);
            const double invSy = 1.0 / (1.0 + dsy);

            for (int y = 2; y < workH - 2; ++y) {
                const std::uint8_t* vRow = vWork.ptr<std::uint8_t>(y);
                const float* oRow = oHp.ptr<float>(y);
                const float* swRow = spatialWeight.ptr<float>(y);
                for (int x = 2; x < workW - 2; ++x) {
                    if (vRow[x] == 0) {
                        continue;
                    }
                    const double dxC = static_cast<double>(x) - tx - cx;
                    const double dyC = static_cast<double>(y) - ty - cy;
                    const double sx = dxC * invSx + cx;
                    const double sy = dyC * invSy + cy;
                    const int ix = static_cast<int>(std::floor(sx));
                    const int iy = static_cast<int>(std::floor(sy));
                    if (ix < 1 || iy < 1 || ix + 1 >= workW - 1 || iy + 1 >= workH - 1) {
                        continue;
                    }
                    const float fx = static_cast<float>(sx - static_cast<double>(ix));
                    const float fy = static_cast<float>(sy - static_cast<double>(iy));
                    auto sampleBilinear = [&](const cv::Mat& mat) -> double {
                        const float* r0 = mat.ptr<float>(iy);
                        const float* r1 = mat.ptr<float>(iy + 1);
                        return static_cast<double>(
                            (r0[ix] * (1.0f - fx) + r0[ix + 1] * fx) * (1.0f - fy)
                            + (r1[ix] * (1.0f - fx) + r1[ix + 1] * fx) * fy);
                    };

                    const double av = sampleBilinear(aHp);
                    const double gx = sampleBilinear(gradX);
                    const double gy = sampleBilinear(gradY);
                    const double err = static_cast<double>(oRow[x]) - av;
                    const double absErr = std::abs(err);
                    const double wHuber = ((absErr <= kHuberDelta) ? 1.0 : (kHuberDelta / absErr))
                        * static_cast<double>(swRow[x]);

                    // 雅可比 d(aHp(sx, sy)) / d(tx, ty, dsx, dsy)
                    double J[4] = {
                        -gx * invSx,
                        -gy * invSy,
                        -gx * dxC * invSx * invSx,
                        -gy * dyC * invSy * invSy,
                    };
                    for (int r = 0; r < dof; ++r) {
                        b.at<double>(r, 0) += wHuber * J[r] * err;
                        for (int c = r; c < dof; ++c) {
                            H.at<double>(r, c) += wHuber * J[r] * J[c];
                        }
                    }
                }
            }

            for (int r = 0; r < dof; ++r) {
                H.at<double>(r, r) += 1e-3;
                for (int c = 0; c < r; ++c) {
                    H.at<double>(r, c) = H.at<double>(c, r);
                }
            }

            cv::Mat step;
            if (!cv::solve(H, b, step, cv::DECOMP_CHOLESKY)) {
                break;
            }
            const double dtx = std::clamp(step.at<double>(0, 0), -2.5, 2.5);
            const double dty = std::clamp(step.at<double>(1, 0), -2.5, 2.5);
            tx = std::clamp(tx + dtx, -maxShiftWorkX, maxShiftWorkX);
            ty = std::clamp(ty + dty, -maxShiftWorkY, maxShiftWorkY);
            double dScaleStep = 0.0;
            if (optimizeScale) {
                const double s0 = std::clamp(step.at<double>(2, 0), -0.01, 0.01);
                const double s1 = std::clamp(step.at<double>(3, 0), -0.01, 0.01);
                dsx = std::clamp(dsx + s0, -0.025, 0.025);
                dsy = std::clamp(dsy + s1, -0.025, 0.025);
                dScaleStep = std::max(std::abs(s0), std::abs(s1));
            }
            if (std::hypot(dtx, dty) < 0.015 && dScaleStep < 1e-4) {
                break;
            }
        }
        outTx = tx;
        outTy = ty;
        outDsx = dsx;
        outDsy = dsy;
    };

    double transTx = 0.0, transTy = 0.0, zero0 = 0.0, zero1 = 0.0;
    refineParams(bestTx, bestTy, false, transTx, transTy, zero0, zero1);
    const AlignScore transScore = evalWarp(transTx, transTy, 0.0, 0.0);

    double affTx = 0.0, affTy = 0.0, affDsx = 0.0, affDsy = 0.0;
    refineParams(transTx, transTy, true, affTx, affTy, affDsx, affDsy);
    const AlignScore affScore = evalWarp(affTx, affTy, affDsx, affDsy);

    double chosenTx = transTx;
    double chosenTy = transTy;
    double chosenDsx = 0.0;
    double chosenDsy = 0.0;
    AlignScore chosenScore = transScore;
    if (affScore.mae < transScore.mae * 0.985 && affScore.ncc > transScore.ncc + 0.005) {
        chosenTx = affTx;
        chosenTy = affTy;
        chosenDsx = affDsx;
        chosenDsy = affDsy;
        chosenScore = affScore;
    }

    const double fullTx = chosenTx * sxToFull;
    const double fullTy = chosenTy * syToFull;
    const bool nonTrivialShift = std::hypot(fullTx, fullTy) >= 0.25
        || std::abs(chosenDsx) * static_cast<double>(width) >= 0.35
        || std::abs(chosenDsy) * static_cast<double>(height) >= 0.35;
    const bool clearlyImproved = (chosenScore.mae < baseScore.mae * 0.985)
        && (chosenScore.ncc > baseScore.ncc + 0.004)
        && (chosenScore.ncc >= 0.25);

    if (!nonTrivialShift || !clearlyImproved) {
        return false;
    }

    // 4) 应用全分辨率亚像素仿射对齐（前向映射：dst(x, y) 来自 src((x - tx - cx)/(1+dsx) + cx)）
    const double scaleX = 1.0 + chosenDsx;
    const double scaleY = 1.0 + chosenDsy;
    const double fullCx = static_cast<double>(width) * 0.5;
    const double fullCy = static_cast<double>(height) * 0.5;
    cv::Mat M(2, 3, CV_64FC1);
    M.at<double>(0, 0) = scaleX;
    M.at<double>(0, 1) = 0.0;
    M.at<double>(0, 2) = fullTx + fullCx * (1.0 - scaleX);
    M.at<double>(1, 0) = 0.0;
    M.at<double>(1, 1) = scaleY;
    M.at<double>(1, 2) = fullTy + fullCy * (1.0 - scaleY);

    cv::Mat srcCopy(height, width, CV_8UC4);
    std::memcpy(srcCopy.data, aiRestoredRgba8Premul, totalBytes);
    cv::Mat dstMat(height, width, CV_8UC4, alignedOutRgba8Premul);
    cv::warpAffine(srcCopy, dstMat, M, cv::Size(width, height), cv::INTER_CUBIC, cv::BORDER_REPLICATE);

    // 预乘 RGBA8 合法性保护
    for (std::size_t i = 0; i < static_cast<std::size_t>(width) * static_cast<std::size_t>(height); ++i) {
        std::uint8_t* px = alignedOutRgba8Premul + i * 4U;
        const std::uint8_t a = px[3];
        if (px[0] > a) px[0] = a;
        if (px[1] > a) px[1] = a;
        if (px[2] > a) px[2] = a;
    }

    if (outShiftX) *outShiftX = fullTx;
    if (outShiftY) *outShiftY = fullTy;
    return true;
}

bool blendAiRestoredRoi(
    const std::uint8_t* origContextRgba8Premul,
    const std::uint8_t* dstBaseRgba8Premul,
    const std::uint8_t* aiRestoredRgba8Premul,
    const std::uint8_t* paintedMaskAlpha8,
    int width,
    int height,
    float opacity01,
    int featherRadiusPx,
    bool seamlessColorMatch,
    std::uint8_t* dstOutRgba8Premul)
{
    if (!origContextRgba8Premul || !dstBaseRgba8Premul || !aiRestoredRgba8Premul
        || !paintedMaskAlpha8 || !dstOutRgba8Premul || width <= 0 || height <= 0) {
        return false;
    }

    const float clampedOp = std::clamp(opacity01, 0.0f, 1.0f);
    if (clampedOp <= 0.0f) {
        return false;
    }

    const std::size_t total = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::uint8_t maxMaskVal = 0;
    for (std::size_t i = 0; i < total; ++i) {
        if (paintedMaskAlpha8[i] > maxMaskVal) {
            maxMaskVal = paintedMaskAlpha8[i];
        }
    }
    if (maxMaskVal == 0) {
        return false;
    }

    // 1) 单向外羽化（Outward-Only Distance Transform Feathering）：
    //    - 用户框选/涂抹的核心区域内部权重严格保持 1.0（100% 替换，绝不让原始污渍/白斑从边缘透出鬼影）；
    //    - 仅在核心区域外侧 featherRadiusPx 缓冲环带内按欧氏距离做余弦平滑衰减 (1.0 -> 0.0)。
    const int feather = std::clamp(featherRadiusPx, 0, 32);
    std::vector<float> blendMask01(total, 0.0f);
    for (std::size_t i = 0; i < total; ++i) {
        blendMask01[i] = static_cast<float>(paintedMaskAlpha8[i]) / 255.0f;
    }

    if (feather > 0) {
        const std::uint8_t coreThresh = (maxMaskVal >= 128) ? 128 : 1;
        cv::Mat outsideBin(height, width, CV_8UC1, cv::Scalar(255));
        for (int y = 0; y < height; ++y) {
            std::uint8_t* oRow = outsideBin.ptr<std::uint8_t>(y);
            const std::uint8_t* mRow = paintedMaskAlpha8 + static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
            for (int x = 0; x < width; ++x) {
                if (mRow[x] >= coreThresh) {
                    oRow[x] = 0;
                }
            }
        }
        cv::Mat distOut;
        cv::distanceTransform(outsideBin, distOut, cv::DIST_L2, cv::DIST_MASK_PRECISE);
        constexpr float kPi = 3.14159265358979323846f;
        const float fRad = static_cast<float>(feather);
        for (int y = 0; y < height; ++y) {
            const float* dRow = distOut.ptr<float>(y);
            const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
            for (int x = 0; x < width; ++x) {
                const float d = dRow[x];
                if (d <= 0.0f) {
                    blendMask01[rowOff + static_cast<std::size_t>(x)] = 1.0f;
                } else if (d < fRad) {
                    const float t = d / fRad;
                    const float wOut = 0.5f * (1.0f + std::cos(kPi * t));
                    float& cur = blendMask01[rowOff + static_cast<std::size_t>(x)];
                    if (wOut > cur) {
                        cur = wOut;
                    }
                }
            }
        }
    }

    // 2) 解包 AI 返回像素与原始上下文像素至直通浮点 [0..255]
    std::vector<Float4> origF(total);
    std::vector<Float4> aiF(total);
    for (std::size_t i = 0; i < total; ++i) {
        const std::uint8_t* op = origContextRgba8Premul + i * 4U;
        const std::uint8_t oa = op[3];
        if (oa > 0) {
            const float inv = 255.0f / static_cast<float>(oa);
            origF[i].c[0] = std::min(255.0f, static_cast<float>(op[0]) * inv);
            origF[i].c[1] = std::min(255.0f, static_cast<float>(op[1]) * inv);
            origF[i].c[2] = std::min(255.0f, static_cast<float>(op[2]) * inv);
            origF[i].c[3] = static_cast<float>(oa);
        }

        const std::uint8_t* ap = aiRestoredRgba8Premul + i * 4U;
        const std::uint8_t aa = ap[3];
        if (aa > 0) {
            const float inv = 255.0f / static_cast<float>(aa);
            aiF[i].c[0] = std::min(255.0f, static_cast<float>(ap[0]) * inv);
            aiF[i].c[1] = std::min(255.0f, static_cast<float>(ap[1]) * inv);
            aiF[i].c[2] = std::min(255.0f, static_cast<float>(ap[2]) * inv);
            aiF[i].c[3] = static_cast<float>(aa);
        }
    }

    // 3) 洞内外跨界谐波无缝融合（Farbman / Poisson Seamless Cloning 等价膜方程）：
    //    以用户原始目标区 coreHole 为边界 ∂Ω，分别在洞外对 orig、洞内对 ai 做严格隔离的掩码归一化低通滤波，
    //    跨界求真实接缝阶跃 δ|∂Ω = orig_out - ai_in，并在全体洞外区域设置非奇异 Dirichlet 边界求解多重网格谐波场：
    //    - 即使 Seedream 保持洞外像素完全不变、仅在洞内产生偏亮/偏粉/色温漂移，也能精准消除可见补丁接缝；
    //    - 同时对极深墨线施加黑场保护，防止暖纸提亮补偿把黑墨洗灰。
    if (seamlessColorMatch) {
        const std::uint8_t coreThresh = (maxMaskVal >= 128) ? 128 : 1;
        std::vector<std::uint8_t> coreHole(total, 0);
        std::vector<std::uint8_t> knownBnd(total, 0);
        std::vector<Float4> deltaField(total);
        int holeCnt = 0;

        for (std::size_t i = 0; i < total; ++i) {
            if (paintedMaskAlpha8[i] >= coreThresh) {
                coreHole[i] = 1;
                ++holeCnt;
            }
        }

        if (holeCnt > 0) {
            // 定义 outerHole（含外羽化缓冲环带）：origOut/aiOut 仅在 outerHole 外部采样，
            // 避免用户涂抹紧贴污渍边角时残留污渍污染边界色差估计；
            // aiIn 仅在 coreHole 内部采样，精准捕获仅发生在洞内的 AI 偏亮/偏粉跳变！
            std::vector<std::uint8_t> outerHole(total, 0);
            int outerFreeCnt = 0;
            for (std::size_t i = 0; i < total; ++i) {
                if (coreHole[i] != 0 || blendMask01[i] >= 0.06f) {
                    outerHole[i] = 1;
                } else if (origF[i].c[3] > 8.0f && aiF[i].c[3] > 8.0f) {
                    ++outerFreeCnt;
                }
            }
            const bool useOuterRing = (outerFreeCnt >= 32);

            cv::Mat origOutRgb(height, width, CV_32FC3, cv::Scalar(0.0f, 0.0f, 0.0f));
            cv::Mat aiOutRgb(height, width, CV_32FC3, cv::Scalar(0.0f, 0.0f, 0.0f));
            cv::Mat outW(height, width, CV_32FC1, cv::Scalar(0.0f));
            cv::Mat aiInRgb(height, width, CV_32FC3, cv::Scalar(0.0f, 0.0f, 0.0f));
            cv::Mat aiInW(height, width, CV_32FC1, cv::Scalar(0.0f));

            for (int y = 0; y < height; ++y) {
                cv::Vec3f* ooRow = origOutRgb.ptr<cv::Vec3f>(y);
                cv::Vec3f* aoRow = aiOutRgb.ptr<cv::Vec3f>(y);
                float* owRow = outW.ptr<float>(y);
                cv::Vec3f* aiRow = aiInRgb.ptr<cv::Vec3f>(y);
                float* awRow = aiInW.ptr<float>(y);
                const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
                for (int x = 0; x < width; ++x) {
                    const std::size_t idx = rowOff + static_cast<std::size_t>(x);
                    const bool isCleanExterior = useOuterRing ? (outerHole[idx] == 0) : (coreHole[idx] == 0);
                    if (isCleanExterior && origF[idx].c[3] > 8.0f && aiF[idx].c[3] > 8.0f) {
                        ooRow[x] = cv::Vec3f(origF[idx].c[0], origF[idx].c[1], origF[idx].c[2]);
                        aoRow[x] = cv::Vec3f(aiF[idx].c[0], aiF[idx].c[1], aiF[idx].c[2]);
                        owRow[x] = 1.0f;
                    }
                    if (coreHole[idx] != 0 && aiF[idx].c[3] > 8.0f) {
                        aiRow[x] = cv::Vec3f(aiF[idx].c[0], aiF[idx].c[1], aiF[idx].c[2]);
                        awRow[x] = 1.0f;
                    }
                }
            }

            const double lpInSigma = std::clamp(static_cast<double>(std::min(width, height)) * 0.015, 1.8, 5.0);
            const double lpOutSigma = std::max(lpInSigma, static_cast<double>(feather) * 0.85 + 1.5);
            cv::Mat origOutBlur, aiOutBlur, outWBlur, aiInBlur, aiInWBlur;
            cv::GaussianBlur(origOutRgb, origOutBlur, cv::Size(0, 0), lpOutSigma);
            cv::GaussianBlur(aiOutRgb, aiOutBlur, cv::Size(0, 0), lpOutSigma);
            cv::GaussianBlur(outW, outWBlur, cv::Size(0, 0), lpOutSigma);
            cv::GaussianBlur(aiInRgb, aiInBlur, cv::Size(0, 0), lpInSigma);
            cv::GaussianBlur(aiInW, aiInWBlur, cv::Size(0, 0), lpInSigma);

            // 沿 ∂(coreHole) 收集洞外边界像素 q，将洁净外区低通 origOutBlur 与紧邻洞内低通 aiInBlur 跨界求差
            struct SeamSample {
                std::size_t idx;
                float d[3];
            };
            std::vector<SeamSample> seamSamples;
            seamSamples.reserve(static_cast<std::size_t>(width + height) * 4U);

            constexpr int kDirs4[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
            for (int y = 0; y < height; ++y) {
                const cv::Vec3f* ooRow = origOutBlur.ptr<cv::Vec3f>(y);
                const float* owRow = outWBlur.ptr<float>(y);
                for (int x = 0; x < width; ++x) {
                    const std::size_t idx = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
                    if (coreHole[idx] != 0 || origF[idx].c[3] <= 8.0f || owRow[x] < 1e-4f) {
                        continue;
                    }
                    cv::Vec3f aiAdjSum(0.0f, 0.0f, 0.0f);
                    int aiAdjCnt = 0;
                    for (const auto& dir : kDirs4) {
                        const int nx = x + dir[0];
                        const int ny = y + dir[1];
                        if (nx < 0 || nx >= width || ny < 0 || ny >= height) {
                            continue;
                        }
                        const std::size_t ni = static_cast<std::size_t>(ny) * static_cast<std::size_t>(width) + static_cast<std::size_t>(nx);
                        if (coreHole[ni] != 0) {
                            const float aw = aiInWBlur.ptr<float>(ny)[nx];
                            if (aw >= 1e-4f) {
                                aiAdjSum += aiInBlur.ptr<cv::Vec3f>(ny)[nx] * (1.0f / aw);
                                ++aiAdjCnt;
                            }
                        }
                    }
                    if (aiAdjCnt > 0) {
                        const cv::Vec3f ol = ooRow[x] * (1.0f / owRow[x]);
                        const cv::Vec3f al = aiAdjSum * (1.0f / static_cast<float>(aiAdjCnt));
                        seamSamples.push_back(SeamSample{idx, {ol[0] - al[0], ol[1] - al[1], ol[2] - al[2]}});
                    }
                }
            }

            if (!seamSamples.empty()) {
                // 计算每通道稳健中位数与 MAD（中位绝对偏差），压制边界偶发高反差墨线错位或残留污点尖峰
                float med[3] = {0.0f, 0.0f, 0.0f};
                float band[3] = {16.0f, 16.0f, 16.0f};
                std::vector<float> tmpVals(seamSamples.size());
                for (int k = 0; k < 3; ++k) {
                    for (std::size_t i = 0; i < seamSamples.size(); ++i) {
                        tmpVals[i] = seamSamples[i].d[k];
                    }
                    const std::size_t mid = tmpVals.size() / 2U;
                    std::nth_element(tmpVals.begin(), tmpVals.begin() + static_cast<std::ptrdiff_t>(mid), tmpVals.end());
                    med[k] = tmpVals[mid];

                    for (std::size_t i = 0; i < seamSamples.size(); ++i) {
                        tmpVals[i] = std::abs(seamSamples[i].d[k] - med[k]);
                    }
                    std::nth_element(tmpVals.begin(), tmpVals.begin() + static_cast<std::ptrdiff_t>(mid), tmpVals.end());
                    const float mad = tmpVals[mid];
                    band[k] = std::clamp(2.5f * mad + 6.0f, 14.0f, 36.0f);
                }

                // 全体有效洞外区域标记为 knownBnd=1（保证多重网格各粗层均具备非奇异 Dirichlet 边界），
                // 紧邻 ∂(coreHole) 的像素写入精确跨界接缝阶跃 robustD，其余外区以 med 占位
                for (std::size_t i = 0; i < total; ++i) {
                    if (coreHole[i] == 0 && origF[i].c[3] > 8.0f) {
                        knownBnd[i] = 1;
                        for (int k = 0; k < 3; ++k) {
                            deltaField[i].c[k] = std::clamp(med[k], -55.0f, 55.0f);
                        }
                        deltaField[i].c[3] = 0.0f;
                    }
                }
                for (const SeamSample& s : seamSamples) {
                    knownBnd[s.idx] = 1;
                    for (int k = 0; k < 3; ++k) {
                        const float robustD = std::clamp(s.d[k], med[k] - band[k], med[k] + band[k]);
                        deltaField[s.idx].c[k] = std::clamp(robustD, -55.0f, 55.0f);
                    }
                    deltaField[s.idx].c[3] = 0.0f;
                }

                const std::vector<PoissonGridLevel> hier = buildPoissonHierarchy(width, height, coreHole, knownBnd);
                std::vector<Float4> smoothDelta;
                solveHarmonicFill(hier, deltaField, smoothDelta);

                for (int y = 0; y < height; ++y) {
                    const cv::Vec3f* ooRow = origOutBlur.ptr<cv::Vec3f>(y);
                    const cv::Vec3f* aoRow = aiOutBlur.ptr<cv::Vec3f>(y);
                    const float* owRow = outWBlur.ptr<float>(y);
                    const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
                    for (int x = 0; x < width; ++x) {
                        const std::size_t i = rowOff + static_cast<std::size_t>(x);
                        if (coreHole[i] != 0) {
                            const float aiLuma = 0.299f * aiF[i].c[0] + 0.587f * aiF[i].c[1] + 0.114f * aiF[i].c[2];
                            // 极暗墨线黑场保护：抑制正值提亮把深黑墨线洗灰，纸底亮区保持 100% 无缝对齐
                            const float darkLiftFactor = std::clamp((aiLuma - 18.0f) / 48.0f, 0.15f, 1.0f);
                            for (int k = 0; k < 3; ++k) {
                                float d = smoothDelta[i].c[k];
                                if (d > 0.0f && aiLuma < 66.0f) {
                                    d *= darkLiftFactor;
                                }
                                aiF[i].c[k] = std::clamp(aiF[i].c[k] + d, 0.0f, 255.0f);
                            }
                        } else if (blendMask01[i] > 1e-4f && owRow[x] >= 1e-4f) {
                            // 单向外羽化环带：按洞外局部低频差对齐（若洞外无偏色则差值为 0，若有全局偏色则同步拉齐）
                            const float invW = 1.0f / owRow[x];
                            const cv::Vec3f dOut = (ooRow[x] - aoRow[x]) * invW;
                            for (int k = 0; k < 3; ++k) {
                                const float d = std::clamp(dOut[k], -55.0f, 55.0f);
                                aiF[i].c[k] = std::clamp(aiF[i].c[k] + d, 0.0f, 255.0f);
                            }
                        }
                    }
                }
            }
        }
    }

    // 4) 按单向外羽化蒙版与不透明度合成至目标图层像素
    std::memcpy(dstOutRgba8Premul, dstBaseRgba8Premul, total * 4U);
    bool anyModified = false;

    for (std::size_t i = 0; i < total; ++i) {
        const float effOp = blendMask01[i] * clampedOp;
        if (effOp <= 1e-4f) {
            continue;
        }

        const Float4& u = aiF[i];
        const float a01 = std::clamp(u.c[3] / 255.0f, 0.0f, 1.0f);
        std::uint8_t srcPremul[4] = {
            static_cast<std::uint8_t>(std::clamp(std::lround(u.c[0] * a01), 0L, 255L)),
            static_cast<std::uint8_t>(std::clamp(std::lround(u.c[1] * a01), 0L, 255L)),
            static_cast<std::uint8_t>(std::clamp(std::lround(u.c[2] * a01), 0L, 255L)),
            static_cast<std::uint8_t>(std::clamp(std::lround(u.c[3]), 0L, 255L)),
        };

        std::uint8_t* dstPx = dstOutRgba8Premul + i * 4U;
        const std::uint8_t before[4] = {dstPx[0], dstPx[1], dstPx[2], dstPx[3]};
        blendRgba8PremulRow(dstPx, srcPremul, 1U, effOp, BlendMode::Normal);

        if (dstPx[0] != before[0] || dstPx[1] != before[1] || dstPx[2] != before[2] || dstPx[3] != before[3]) {
            anyModified = true;
        }
    }

    return anyModified;
}

std::vector<MaskClusterBox> clusterPaintedMaskComponents(
    const std::uint8_t* maskAlpha8,
    int width,
    int height,
    int mergeGapPx,
    int maxMergedSpanPx)
{
    std::vector<MaskClusterBox> out;
    if (!maskAlpha8 || width <= 0 || height <= 0) {
        return out;
    }

    cv::Mat bin(height, width, CV_8UC1, cv::Scalar(0));
    bool anyNonZero = false;
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* srcRow = maskAlpha8 + static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
        std::uint8_t* dstRow = bin.ptr<std::uint8_t>(y);
        for (int x = 0; x < width; ++x) {
            if (srcRow[x] > 0) {
                dstRow[x] = 255;
                anyNonZero = true;
            }
        }
    }
    if (!anyNonZero) {
        return out;
    }

    cv::Mat labels;
    cv::Mat stats;
    cv::Mat centroids;
    const int numLabels = cv::connectedComponentsWithStats(bin, labels, stats, centroids, 8, CV_32S);
    if (numLabels <= 1) {
        return out;
    }

    struct RectBox {
        int x0 = 0;
        int y0 = 0;
        int x1 = 0; // exclusive
        int y1 = 0; // exclusive
    };
    std::vector<RectBox> boxes;
    boxes.reserve(static_cast<std::size_t>(numLabels - 1));
    for (int i = 1; i < numLabels; ++i) {
        const int bx = stats.at<int>(i, cv::CC_STAT_LEFT);
        const int by = stats.at<int>(i, cv::CC_STAT_TOP);
        const int bw = stats.at<int>(i, cv::CC_STAT_WIDTH);
        const int bh = stats.at<int>(i, cv::CC_STAT_HEIGHT);
        if (bw > 0 && bh > 0) {
            boxes.push_back(RectBox{bx, by, bx + bw, by + bh});
        }
    }
    if (boxes.empty()) {
        return out;
    }

    const int gap = std::max(0, mergeGapPx);
    const int maxSpan = std::max(64, maxMergedSpanPx);

    // 迭代贪心合并空间距离 <= mergeGapPx 且合并后跨度 <= maxMergedSpanPx 的邻近连通域
    bool mergedAny = true;
    while (mergedAny && boxes.size() > 1U) {
        mergedAny = false;
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            for (std::size_t j = i + 1U; j < boxes.size(); ++j) {
                const RectBox& a = boxes[i];
                const RectBox& b = boxes[j];
                const int dx = std::max(0, std::max(a.x0 - b.x1, b.x0 - a.x1));
                const int dy = std::max(0, std::max(a.y0 - b.y1, b.y0 - a.y1));
                if (dx > gap || dy > gap) {
                    continue;
                }
                const int ux0 = std::min(a.x0, b.x0);
                const int uy0 = std::min(a.y0, b.y0);
                const int ux1 = std::max(a.x1, b.x1);
                const int uy1 = std::max(a.y1, b.y1);
                if (std::max(ux1 - ux0, uy1 - uy0) > maxSpan) {
                    continue;
                }
                boxes[i] = RectBox{ux0, uy0, ux1, uy1};
                boxes.erase(boxes.begin() + static_cast<std::ptrdiff_t>(j));
                mergedAny = true;
                break;
            }
            if (mergedAny) {
                break;
            }
        }
    }

    // 按从上到下（行带容差 64px）、从左到右排序，保证分块修复进度符合视觉阅读顺序
    std::sort(boxes.begin(), boxes.end(), [](const RectBox& a, const RectBox& b) {
        const int rowA = a.y0 / 64;
        const int rowB = b.y0 / 64;
        if (rowA != rowB) {
            return rowA < rowB;
        }
        return a.x0 < b.x0;
    });

    out.reserve(boxes.size());
    for (const RectBox& b : boxes) {
        out.push_back(MaskClusterBox{b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0});
    }
    return out;
}

} // namespace yh::algo
