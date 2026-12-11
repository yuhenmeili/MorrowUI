//
// Created by lance on 2026/9/7.
//

#ifndef MORROW_GUI_FONTUTILS_H
#define MORROW_GUI_FONTUTILS_H
#include <cstdint>
#include <vector>
namespace morrow {
namespace FontUtils {
// ── 自造 SDF：coverage 位图 + 精确欧氏距离变换（Felzenszwalb 1D EDT）──
// stb_truetype v1.26 的 stbtt_GetGlyphSDF 不处理三次贝塞尔（STBTT_vcubic）：
// stbtt__compute_crossings_x 与求距循环只覆盖 vline/vcurve，因此 CFF/OTF
// 字体（MorrowSansCN 等，CJK 字形以三次曲线为主）的绕数判定错乱、产生
// 碎片伪影；TrueType（.ttf/.ttc，二次曲线）则正常（msyh/simhei 实测通过）。
// 本路径对任意字体稳定，边缘定位：平直边缘亚像素精确（边界纹素对锚定
// 校正，整条距离剖面统一指向真实边缘），凸角/凹角处 ≤ 0.5px，作为默认
// SDF 生成方式；矢量亚像素精确的 GlyphSdf 方式作为可选项，由
// DynamicFont::LoadFromFile 的 method 参数选择。两条路径的单元均为
// "字形框 ± SDF_SPREAD"、内容在 (SDF_SPREAD, SDF_SPREAD) 处，
// bearing = 字形框 - SDF_SPREAD（墨迹落在字形框的度量位置）。

constexpr int kEdtInf = 0x100000;

// Felzenszwalb-Huttenlocher 一维平方距离变换（lower envelope）
void edt1d(const std::vector<int>& f, int n, std::vector<int>& d);

// grid: 每格为"到目标集合的平方距离"；目标集合的格初值为 0，其余求精确 EDT。
void edt2d(std::vector<int>& grid, int width, int height);

// coverage 位图 → SDF 字节图（0..255，onedge 值编码 0 距离）
void encodeSdfFromCoverage(const unsigned char* coverage, int width, int height, int onedge, float pixelDistScale, std::vector<unsigned char>& out);

// ── EDT 暂存缓冲：跨字形复用，消除每字形数百次堆分配 ──
struct EdtWorkspace {
    std::vector<int> v, f, d, src1d, srcRow, srcA, srcB, distOutside, distInside, zI;
    std::vector<long long> zLL;
};

// encodeSdfFromCoverage 的等价快路径：算法逐步一致，仅 (1) 复用暂存缓冲
// (2) int 代替 long long (3) std::lround 换成等价的 double 加法取整——
// 输出逐字节一致（开发机对 2,986 汉字 + 94 拉丁字形比对 0 差异，
// 见 FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md §4.10 / 附录 A）。
void encodeSdfFromCoverageFast(const unsigned char* coverage, int width, int height, int onedge, float pixelDistScale,
                               std::vector<unsigned char>& out, EdtWorkspace& ws);

// 生成入口（自动选择实现 + 可选在线比对）：
//   默认走快路径；MORROW_SDF_FAST=0 回退参照实现；
//   MORROW_SDF_FAST_COMPARE=1 时每个字形同时跑两份并逐字节比对，
//   不一致计入 fastPathMismatchCount()（在线回归，仓库无单测时唯一的
//   确定性校验手段）。线程安全（暂存缓冲为 thread_local）。
void encodeGlyphSdf(const unsigned char* coverage, int width, int height, int onedge, float pixelDistScale,
                    std::vector<unsigned char>& out);

// 调用方自持工作区的入口：行为与上面完全一致，只是暂存缓冲由调用方提供。
// 供工线程在栈上持有 EdtWorkspace 使用——部分工具链（MinGW GCC 13.1 posix
// 模型）在同线程多个带析构 thread_local 的退出析构上崩溃（评估文档 4.1 R3），
// 工线程不得依赖 thread_local 析构；栈上对象随 WorkerLoop 返回即析构，
// 早于线程退出路径。
void encodeGlyphSdf(const unsigned char* coverage, int width, int height, int onedge, float pixelDistScale,
                    std::vector<unsigned char>& out, EdtWorkspace& ws);

// 在线比对发现的不一致字节数（仅在 MORROW_SDF_FAST_COMPARE=1 时累计）
uint64_t fastPathMismatchCount();
}  // namespace FontUtils
}  // namespace morrow
#endif  // MORROW_GUI_FONTUTILS_H
