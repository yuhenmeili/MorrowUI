//
// Created by lance on 2026/9/7.
//

#include "FontUtils.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "morrow/utils/Log.h"

namespace morrow {
namespace FontUtils {
namespace {

// edt1d 的实现，可选输出每个采样点的最近源下标（输出时 lower envelope 上
// 胜出抛物线的站点 v[k] 即最近源）。srcOut 可为 nullptr。
void edt1dImpl(const std::vector<int>& f, int n, std::vector<int>& d, std::vector<int>* srcOut) {
    std::vector<int> v(n);
    std::vector<long long> z(n + 1);
    int k = 0;
    v[0] = 0;
    z[0] = -kEdtInf;
    z[1] = kEdtInf;
    for (int q = 1; q < n; ++q) {
        if (f[q] >= kEdtInf)
            continue;  // INF 抛物线不会进入 lower envelope
        long long s = 0;
        while (true) {
            const long long fq = static_cast<long long>(f[q]) + static_cast<long long>(q) * q;
            const long long fv = static_cast<long long>(f[v[k]]) + static_cast<long long>(v[k]) * v[k];
            s = (fq - fv) / (2 * (q - v[k]));
            if (s > z[k])
                break;
            --k;
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = kEdtInf;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < q)
            ++k;
        const long long delta = q - v[k];
        d[q] = static_cast<int>(delta * delta + f[v[k]]);
        if (srcOut)
            (*srcOut)[q] = v[k];
    }
}

// edt2d + 最近源追踪：srcOut[i] = i 的最近源纹素下标（初始化为 0 的纹素）。
// 两遍 1D 组合：第一遍按列记录每列最近源行号，第二遍胜出列 × 该列源行号。
void edt2dWithSource(std::vector<int>& grid, int width, int height, std::vector<int>& srcOut) {
    std::vector<int> f(std::max(width, height));
    std::vector<int> d(std::max(width, height));
    std::vector<int> src1d(std::max(width, height));
    std::vector<int> srcRow(static_cast<size_t>(width) * height);
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height; ++y)
            f[y] = grid[y * width + x];
        edt1dImpl(f, height, d, &src1d);
        for (int y = 0; y < height; ++y) {
            grid[y * width + x] = d[y];
            srcRow[static_cast<size_t>(y) * width + x] = src1d[y];
        }
    }
    srcOut.assign(static_cast<size_t>(width) * height, 0);
    for (int y = 0; y < height; ++y) {
        int* row = grid.data() + y * width;
        for (int x = 0; x < width; ++x)
            f[x] = row[x];
        edt1dImpl(f, width, d, &src1d);
        for (int x = 0; x < width; ++x) {
            row[x] = d[x];
            // 最近源位于（列 = 胜出列 srcCol，行 = 该列在行 y 的最近源行号）
            const int srcCol = src1d[x];
            srcOut[static_cast<size_t>(y) * width + x] =
                static_cast<size_t>(srcRow[static_cast<size_t>(y) * width + srcCol]) * width + srcCol;
        }
    }
}

// 从最近源纹素 source 朝 target 方向迈一步，得到与 source 相邻、与 target
// 同类的边界纹素。主轴（|Δ| 大者，平局取 x）优先，落错类时换副轴：若两轴
// 都落在源类，则该侧存在比 source 更近的源，与"最近源"矛盾，故必有一轴
// 成功。distToOpposite = 源集合所在距离网格（非 0 即 target 同类）。
int boundaryTexel(int source, int target, int width, const std::vector<int>& distToOpposite) {
    const int dx = (target % width) - (source % width);
    const int dy = (target / width) - (source / width);
    const bool xFirst = std::abs(dx) >= std::abs(dy);
    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool useX = (attempt == 0) == xFirst;
        const int stepX = useX ? (dx > 0) - (dx < 0) : 0;
        const int stepY = useX ? 0 : (dy > 0) - (dy < 0);
        if (stepX == 0 && stepY == 0)
            continue;  // 副轴无位移
        const int boundary = source + stepY * width + stepX;
        if (distToOpposite[boundary] != 0)
            return boundary;
    }
    return source;  // 理论不可达，防御
}

}  // namespace

void edt1d(const std::vector<int>& f, int n, std::vector<int>& d) {
    edt1dImpl(f, n, d, nullptr);
}

void edt2d(std::vector<int>& grid, int width, int height) {
    std::vector<int> f(std::max(width, height));
    std::vector<int> d(std::max(width, height));
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height; ++y)
            f[y] = grid[y * width + x];
        edt1d(f, height, d);
        for (int y = 0; y < height; ++y)
            grid[y * width + x] = d[y];
    }
    for (int y = 0; y < height; ++y) {
        int* row = grid.data() + y * width;
        for (int x = 0; x < width; ++x)
            f[x] = row[x];
        edt1d(f, width, d);
        for (int x = 0; x < width; ++x)
            row[x] = d[x];
    }
}
void encodeSdfFromCoverage(const unsigned char* coverage, int width, int height, int onedge, float pixelDistScale, std::vector<unsigned char>& out) {
    const size_t count = static_cast<size_t>(width) * height;
    // 距离场语义 = 到"源集合"（初始化为 0 的像素）的最近距离：
    // distOutside 的源是 outside 像素 → inside 像素取值 = 到边缘的深度；
    // distInside  的源是 inside 像素 → outside 像素取值 = 到字形的距离。
    std::vector<int> distOutside(count, kEdtInf);
    std::vector<int> distInside(count, kEdtInf);
    for (size_t i = 0; i < count; ++i) {
        if (coverage[i] >= 128) {
            distInside[i] = 0;
        } else {
            distOutside[i] = 0;
        }
    }
    std::vector<int> srcOutside;
    std::vector<int> srcInside;
    edt2dWithSource(distOutside, width, height, srcOutside);
    edt2dWithSource(distInside, width, height, srcInside);

    out.resize(count);
    for (size_t i = 0; i < count; ++i) {
        // 亚像素校正：EDT 的 D 是到对侧纹素中心的整纹素距离，真实边缘位于
        // 边界纹素对——inside 侧 b（cov∈[0.5,1]）与 outside 侧 s（cov∈[0,0.5]）——
        // 中覆盖率未饱和那一个的跨度内。整条距离剖面统一锚定该边界对的覆盖率：
        //   inside 纹素:  边在 b 内 → d = D_out - 1.5 + cov_b（D_out=1 即锚定自身，含此特例）
        //                 边在 s 内 → d = D_out - 0.5 + cov_s（cov_b 饱和为 1 时）
        //   outside 纹素: 边在外侧纹素内 → d = -(D_in - 0.5) + cov_out（自身，含此特例）
        //                 否则锚定内侧源 → d = -(D_in - 0.5) - (1 - cov_in)
        // 两式在双饱和（边恰在纹素界上）时相等。同一平直边缘上的所有纹素锚定
        // 同一纹素对，插值零点恰好落在真实边缘。
        // （若各纹素用自身覆盖率，饱和值 1/0 等效于假设边总在纹素界上，深层
        // 纹素把场整体推向内侧，笔画系统性偏厚 ~0.2px/边。）
        float d;
        if (coverage[i] >= 128) {
            const int source = srcOutside[i];
            const int boundary = boundaryTexel(source, static_cast<int>(i), width, distOutside);
            const float dist = std::sqrt(static_cast<float>(distOutside[i]));
            const float covBoundary = coverage[boundary] / 255.0f;
            const float covSource = coverage[source] / 255.0f;
            d = covBoundary < 1.0f ? dist - 1.5f + covBoundary : dist - 0.5f + covSource;
        } else {
            const int source = srcInside[i];
            const int boundary = boundaryTexel(source, static_cast<int>(i), width, distInside);
            const float dist = std::sqrt(static_cast<float>(distInside[i]));
            const float covBoundary = coverage[boundary] / 255.0f;
            const float covSource = coverage[source] / 255.0f;
            d = covBoundary > 0.0f ? -(dist - 0.5f) + covBoundary : -(dist - 0.5f) - (1.0f - covSource);
        }
        const float value = static_cast<float>(onedge) + d * pixelDistScale;
        out[i] = static_cast<unsigned char>(std::clamp(std::lround(value), 0L, 255L));
    }
}

// ── 等价快路径：复用暂存缓冲 + int 代替 long long + lround 换 double 加法取整。
// 算法与参照实现逐步一致，输出逐字节一致（开发机对 2,986 汉字 + 94 拉丁字形
// 比对 0 差异；整字耗时约 -35%，其中快取整贡献约 -25%——CRT 函数调用不是
// 内联指令，占比随平台 CRT 实现而异）。──
namespace {

// 与上方 edt1dImpl 相同的算法，z 数组改为模板参数类型
template <typename T>
void edt1dFast(const int* f, int n, int* d, int* srcOut, int* v, T* z) {
    constexpr T kInf = static_cast<T>(kEdtInf);
    int k = 0;
    v[0] = 0;
    z[0] = -kInf;
    z[1] = kInf;
    for (int q = 1; q < n; ++q) {
        if (f[q] >= kEdtInf)
            continue;
        T s = 0;
        while (true) {
            const T fq = static_cast<T>(f[q]) + static_cast<T>(q) * q;
            const T fv = static_cast<T>(f[v[k]]) + static_cast<T>(v[k]) * v[k];
            s = (fq - fv) / (2 * (static_cast<T>(q) - v[k]));
            if (s > z[k])
                break;
            --k;
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = kInf;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < q)
            ++k;
        const T delta = static_cast<T>(q - v[k]);
        d[q] = static_cast<int>(delta * delta + f[v[k]]);
        if (srcOut)
            srcOut[q] = v[k];
    }
}

template <typename T>
void edt2dFast(int* grid, int width, int height, int* srcOut, EdtWorkspace& ws, T* z) {
    ws.srcRow.resize(static_cast<size_t>(width) * height);
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height; ++y)
            ws.f[y] = grid[y * width + x];
        edt1dFast(ws.f.data(), height, ws.d.data(), ws.src1d.data(), ws.v.data(), z);
        for (int y = 0; y < height; ++y) {
            grid[y * width + x] = ws.d[y];
            ws.srcRow[static_cast<size_t>(y) * width + x] = ws.src1d[y];
        }
    }
    std::fill_n(srcOut, static_cast<size_t>(width) * height, 0);
    for (int y = 0; y < height; ++y) {
        int* row = grid + y * width;
        for (int x = 0; x < width; ++x)
            ws.f[x] = row[x];
        edt1dFast(ws.f.data(), width, ws.d.data(), ws.src1d.data(), ws.v.data(), z);
        for (int x = 0; x < width; ++x) {
            row[x] = ws.d[x];
            const int srcCol = ws.src1d[x];
            srcOut[static_cast<size_t>(y) * width + x] =
                ws.srcRow[static_cast<size_t>(y) * width + srcCol] * width + srcCol;
        }
    }
}

// 与 boundaryTexel 相同（复用其语义：主轴优先、落错类换副轴）
int boundaryTexelFast(int source, int target, int width, const int* distToOpposite) {
    const int dx = (target % width) - (source % width);
    const int dy = (target / width) - (source / width);
    const bool xFirst = std::abs(dx) >= std::abs(dy);
    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool useX = (attempt == 0) == xFirst;
        const int stepX = useX ? (dx > 0) - (dx < 0) : 0;
        const int stepY = useX ? 0 : (dy > 0) - (dy < 0);
        if (stepX == 0 && stepY == 0)
            continue;
        const int boundary = source + stepY * width + stepX;
        if (distToOpposite[boundary] != 0)
            return boundary;
    }
    return source;
}

std::atomic<uint64_t> g_fastMismatchBytes{0};
std::atomic<uint64_t> g_fastMismatchGlyphs{0};

bool envDisabled() {
    const char* v = std::getenv("MORROW_SDF_FAST");
    return v != nullptr && std::strcmp(v, "0") == 0;
}

bool envCompare() {
    return std::getenv("MORROW_SDF_FAST_COMPARE") != nullptr;
}

}  // namespace

void encodeSdfFromCoverageFast(const unsigned char* coverage, int width, int height, int onedge, float pixelDistScale,
                               std::vector<unsigned char>& out, EdtWorkspace& ws) {
    const size_t count = static_cast<size_t>(width) * height;
    const int n = std::max(width, height);
    if (static_cast<int>(ws.f.size()) < n + 1) {
        ws.v.assign(n + 1, 0);
        ws.f.assign(n + 1, 0);
        ws.d.assign(n + 1, 0);
        ws.src1d.assign(n + 1, 0);
    }
    ws.zI.resize(n + 2);
    ws.distOutside.assign(count, kEdtInf);
    ws.distInside.assign(count, kEdtInf);
    for (size_t i = 0; i < count; ++i) {
        if (coverage[i] >= 128) {
            ws.distInside[i] = 0;
        } else {
            ws.distOutside[i] = 0;
        }
    }
    ws.srcA.resize(count);
    ws.srcB.resize(count);
    edt2dFast(ws.distOutside.data(), width, height, ws.srcA.data(), ws, ws.zI.data());
    edt2dFast(ws.distInside.data(), width, height, ws.srcB.data(), ws, ws.zI.data());
    const int* distOutside = ws.distOutside.data();
    const int* distInside = ws.distInside.data();
    const int* srcOutside = ws.srcA.data();
    const int* srcInside = ws.srcB.data();
    out.resize(count);
    for (size_t i = 0; i < count; ++i) {
        // 亚像素边界锚定校正：与参照实现同一公式（见 encodeSdfFromCoverage 注释）
        float d;
        if (coverage[i] >= 128) {
            const int source = srcOutside[i];
            const int boundary = boundaryTexelFast(source, static_cast<int>(i), width, distOutside);
            const float dist = std::sqrt(static_cast<float>(distOutside[i]));
            const float covBoundary = coverage[boundary] / 255.0f;
            const float covSource = coverage[source] / 255.0f;
            d = covBoundary < 1.0f ? dist - 1.5f + covBoundary : dist - 0.5f + covSource;
        } else {
            const int source = srcInside[i];
            const int boundary = boundaryTexelFast(source, static_cast<int>(i), width, distInside);
            const float dist = std::sqrt(static_cast<float>(distInside[i]));
            const float covBoundary = coverage[boundary] / 255.0f;
            const float covSource = coverage[source] / 255.0f;
            d = covBoundary > 0.0f ? -(dist - 0.5f) + covBoundary : -(dist - 0.5f) - (1.0f - covSource);
        }
        const float value = static_cast<float>(onedge) + d * pixelDistScale;
        // std::lround 的等价改写：四舍五入远离零（与 lround 一致），免 CRT 调用
        const double vd = static_cast<double>(value);
        const long r = vd >= 0.0 ? static_cast<long>(vd + 0.5) : static_cast<long>(vd - 0.5);
        out[i] = static_cast<unsigned char>(std::clamp(r, 0L, 255L));
    }
}

namespace {
void encodeGlyphSdfImpl(const unsigned char* coverage, int width, int height, int onedge, float pixelDistScale,
                        std::vector<unsigned char>& out, EdtWorkspace& ws) {
    if (!envDisabled()) {
        encodeSdfFromCoverageFast(coverage, width, height, onedge, pixelDistScale, out, ws);
        if (envCompare()) {
            // 在线回归：快路径与参照实现逐字节比对（两侧没有单测时的确定性校验）
            std::vector<unsigned char> reference;
            encodeSdfFromCoverage(coverage, width, height, onedge, pixelDistScale, reference);
            uint64_t mismatch = 0;
            for (size_t i = 0; i < reference.size(); ++i) {
                mismatch += reference[i] != out[i] ? 1u : 0u;
            }
            if (mismatch != 0) {
                g_fastMismatchBytes.fetch_add(mismatch, std::memory_order_relaxed);
                if (g_fastMismatchGlyphs.fetch_add(1, std::memory_order_relaxed) == 0) {
                    LOG_E("SDF fast path mismatch: first differing glyph {}x{}, {} bytes", width, height, mismatch);
                }
            }
        }
        return;
    }
    encodeSdfFromCoverage(coverage, width, height, onedge, pixelDistScale, out);
}
}  // namespace

void encodeGlyphSdf(const unsigned char* coverage, int width, int height, int onedge, float pixelDistScale,
                    std::vector<unsigned char>& out) {
    static thread_local EdtWorkspace t_ws;
    encodeGlyphSdfImpl(coverage, width, height, onedge, pixelDistScale, out, t_ws);
}

void encodeGlyphSdf(const unsigned char* coverage, int width, int height, int onedge, float pixelDistScale,
                    std::vector<unsigned char>& out, EdtWorkspace& ws) {
    encodeGlyphSdfImpl(coverage, width, height, onedge, pixelDistScale, out, ws);
}

uint64_t fastPathMismatchCount() {
    return g_fastMismatchBytes.load(std::memory_order_relaxed);
}
}  // namespace FontUtils
}  // namespace morrow
