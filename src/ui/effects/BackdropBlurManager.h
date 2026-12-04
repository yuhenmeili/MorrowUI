//
// BackdropBlurManager — 共享 Kawase 背景模糊链的帧编排器
//（KAWASE_BACKDROP_BLUR_PROPOSAL.md §5 / §6 S2；刷新解耦设计见
// docs/road_map/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md）。
//
// 帧结构由 BatchManager::renderBatches 驱动：
//
//   [脏] 3a  绑定 backdrop RT，只在本帧刷新区域内清屏；
//             BatchManager 把与区域相交的 underlay 批次 + displayLayer < boundary
//             的批次画进 RT（scissor = 批次裁剪 ∩ 区域）
//   [脏] 3b  链：逐级 kawase 至本帧最大所需层级，每个刷新区域各画一次；
//             结束后回到屏幕目标（默认帧缓冲或镜像模式的内容 RT）
//       3c  屏幕路径与无模糊路径一致：边界以下内容直绘 → 模糊面片（采样本帧
//           新算或缓存的链纹理）→ 边界以上批次
//
// 屏幕不再经 backdrop RT 回屏合成：背景（含视频）每帧照常直绘，模糊只是屏幕
// 内容的派生缓存。判脏只决定"链要不要重算"——漏判的后果是模糊略旧，而不是
// 背景冻结。
//
// 刷新区域：每个面片按所用层级外扩一个矩形，相互重叠的合并（上限 kMaxRegions，
// 超出退化为单一包围盒）。区域外的 RT / 链纹素是陈旧数据，但按余量推导面片
// 读不到。面片的 influence 矩形不再被已刷新区域覆盖时（面片移动），本帧按整屏
// 刷新一次，之后内容不变则一直 clean。
//
// 判脏签名分两份：
//   structSig   backdrop 段全部渲染项的结构 / Transform / 材质（uniform 修订 +
//               shader / 管线状态 / 纹理绑定身份）/ Mesh —— 任何变化立即刷新
//   contentSig  仅"落在面片影响区内"的带纹理项的纹理内容修订号 —— 不在玻璃下
//               的视频换帧不再触发链
//
// backdrop RT 取 ½ 分辨率：它只作链的模糊源。Standard 档下恰为 L0 的基准分辨率，
// L0 免降采样；各层级分辨率与模糊强度不变。
//
// 分级（§5.2）：半径量化到 L0'/L1'/L2' 三个采样层级（1/2、1/4、1/8 分辨率，
// LowCost 档为 1/4、1/8、1/16），层内不再连续可调。
//
// 模糊面片不走 BatchManager 的通用收集通道（相邻合批无法把分散在各面板
// 之前的面片合成一批），而是由 BackdropBlur 组件每帧 submitQuad 提交、
// 这里按 (层级对, clipRect) 在 CPU 侧合并成自管 VBO 绘制——同组面片恒为
// 1 个 draw call，且不依赖 SSBO 能力（无非 SSBO 回退分叉）。
//
// 全局开关 setEnabled(false)：模糊面片降级为 tint 纯色面板（由组件走普通
// 通道注册），本管理器不再参与帧结构，模糊子系统零成本（§5.7）。
//

#ifndef MORROW_UI_EFFECTS_BACKDROPBLURMANAGER_H
#define MORROW_UI_EFFECTS_BACKDROPBLURMANAGER_H

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "BatchDataDefine.h"
#include "morrow/effects/BackdropBlur.h"
#include "morrow/Material.h"
#include "Matrix4.h"
#include "OffscreenRenderTarget.h"
#include "Rect.h"
#include "Vector2.h"
#include "Vector4.h"
#include "morrow/utils/Singleton.h"

namespace morrow {
struct FrameState;
using FrameStateSharedPtr = std::shared_ptr<FrameState>;

class BackdropBlurManager : public Singleton<BackdropBlurManager> {
    friend class Singleton<BackdropBlurManager>;

public:
    /// 必须用 .cpp 里的 out-of-line 定义，不能用基类 Singleton 的内联
    /// getInstance——内联模板静态会在 exe 与 DLL 各实例化一份，宿主应用
    /// 直接调 getInstance 改的是 exe 侧副本，渲染器读的 DLL 侧副本纹丝不动
    /// （表现为 demo 档位/开关点了没反应）。
    static BackdropBlurManager& getInstance();

    /// 全局运行时开关（§5.7）：关闭后模糊面片降级为 tint 面板、不再分段；
    /// 组件不销毁，重开即恢复。翻转只改标志位，下一帧生效。
    /// RT 链短暂保留以便快速重开；重开时缓存失效，强制重算一次。
    void setEnabled(bool enabled);

    bool isEnabled() const;

    /// 切换启动 / 运行档位。Off 会连带关闭开关（仅由档位引入的关闭会在切回
    /// Standard/LowCost 时自动恢复）；Standard ↔ LowCost 重建 RT 链（懒分配，
    /// 释放命令经渲染命令流按序执行，等价 fence 安全回收）。
    void setQuality(BackdropBlurQuality quality);

    BackdropBlurQuality getQuality() const;

    /// BackdropBlur 组件在 update 阶段提交一个模糊面片（世界矩阵与尺寸取自
    /// 属主 Transform；displayLayer 取自属主 Widget，用于推导分段边界）。
    /// levelF 为连续采样层级（0..kMaxLevel）：整数部分取该层级纹理，小数
    /// 部分在相邻层级间双层混合插值（S3 半径动画）。clipRect 取自提交时的
    /// frameState->currentClip（滚动容器等裁剪，S3 专项）。
    void submitQuad(const Matrix4& worldMatrix, const Vector2& size, float rounding, const Vector4& tint, float levelF, int32_t displayLayer,
                    const ClipRect& clipRect);

    /// 本帧是否存在活跃模糊（enabled 且已提交面片）。
    bool isFrameActive() const;

    /// 分段边界：本帧全部模糊面片属主的最小 displayLayer。严格小于边界的
    /// 批次属于模糊源（可能进 backdrop RT），其余画在模糊面片之后。
    [[nodiscard]] int32_t getBoundaryLayer() const;

    /// 半径 → 采样层级（§5.2 映射表）：0 < r ≤ 12 → L0，12 < r ≤ 40 → L1，
    /// r > 40 → L2。层内半径不再连续可调（分级量化是刻意取舍；半径动画用
    /// 组件的 setBlurLevel 双层插值表达）。
    static uint8_t quantizeRadius(float blurRadius);

    /// 阶段 3a 开始：归并本帧刷新区域、比对签名判脏。脏时绑定 backdrop RT、在各
    /// 刷新区域内清屏并返回 true（随后 BatchManager 把与区域相交的边界以下批次
    /// 画进 RT，再调 endBackdropPass）。clean 或 RT 链未就绪时返回 false，不触碰
    /// 任何 GPU 状态，面片沿用上一帧的链纹理。
    bool beginBackdropPass(const FrameStateSharedPtr& frameState, const std::vector<RenderBatch>& batches);

    /// 批次与各刷新区域的相交位掩码（第 r 位 = 与第 r 个刷新区域相交；整屏刷新
    /// 时全为 1）。仅在 beginBackdropPass 返回 true 到 endBackdropPass 之间有效，
    /// 同一帧内按批次缓存。
    uint32_t regionMaskForBatch(const RenderBatch& batch);

    /// 把"批次裁剪 ∩ 第 regionIndex 个刷新区域"设为 backdrop RT 的 scissor。
    /// 交为空（整批在该区域内不可见）时返回 false，调用方跳过该次绘制。
    bool applyRegionClip(const ClipRect& clipRect, size_t regionIndex);

    /// 本帧刷新区域个数（beginBackdropPass 返回 true 到 endBackdropPass 之间有效）
    [[nodiscard]] size_t getRefreshRegionCount() const { return m_refreshRegions.size(); }

    /// 阶段 3b：跑链（每个刷新区域各画一次，逐级至本帧最大所需层级），回到
    /// 屏幕目标，并记录已刷新区域与签名。
    void endBackdropPass(const FrameStateSharedPtr& frameState);

    /// 显式使缓存失效：下一渲染帧强制重算。给引擎看不到的内容变化留的逃逸口
    ///（如生产者原地写 OES 缓冲、应用没有逐帧调 setTextureData）。
    void invalidate();

    /// 阶段 3c：按分组烘焙模糊面片并绘制（采样本帧新算或缓存的链纹理）。
    void renderBlurQuads(const FrameStateSharedPtr& frameState);

    /// 帧收尾：清空本场面片提交，重置分段边界与最大所需层级。
    void endFrame();

    [[nodiscard]] const BackdropBlurStats& getStats() const { return m_stats; }

    void resetStats() { m_stats = BackdropBlurStats{}; }

    /// 释放全部 GPU 资源（GlobalObject::destroy 时调用，渲染线程仍存活）。
    /// 静态单例析构时渲染设备已销毁，故析构函数不再触碰 GPU 资源。
    void destroy();

private:
    BackdropBlurManager() = default;

    ~BackdropBlurManager() = default;

    struct BlurQuad {
        Matrix4 worldMatrix;
        Vector2 size;
        float rounding = 0.0f;
        Vector4 tint;
        float level = 0.0f; // 连续采样层级（整数部分 = 层级，小数 = 双层插值因子）
        int32_t displayLayer = 0;
        ClipRect clipRect; // 提交时的裁剪栈（滚动容器等），绘制时转 scissor
    };

    /// 链上一个层级：降采样输入 RT + kawase 输出 RT（后者即该层级采样层 Li'）。
    struct ChainLevel {
        std::unique_ptr<OffscreenRenderTarget> downsampledRT;
        std::unique_ptr<OffscreenRenderTarget> blurredRT;
    };

    /// 一个刷新区域（屏幕像素系，左上原点、Y 向下，已钳到屏幕内）：面片屏幕矩形
    /// 按所用层级外扩渲染余量后的范围，即 RT / 链实际重算的范围。面片的 influence
    ///（输出真实依赖的内容范围）单独记在 m_quadInfluences，逐面片保存、不随区域并块。
    using BlurRegion = Math::Rect;

    /// 懒创建 / 随窗口尺寸与档位重建 RT 链与 pass 材质。
    void ensureResources(int32_t framebufferWidth, int32_t framebufferHeight);

    /// 释放 RT 链与面片 VBO（档位切换 / destroy 用；材质与全屏面片保留）。
    void releaseChainResources();

    /// 构建链 pass 共用的全屏裁剪空间面片（-1..1，Position + UV 平面布局）。
    void buildPassQuad();

    /// 由本帧面片归并刷新区域，并记下各面片的 influence 矩形（与 m_quads 同序）。
    void computeRegions();

    /// 比对签名与有效区域，结果写 m_fullScreenRefresh；返回本帧是否需要重算。
    bool computeFrameDirty(const std::vector<RenderBatch>& batches);

    /// 连续层级 → 余量档位（向上取整，钳到 kMaxLevel）：带小数的层级按更高一级算。
    static uint8_t levelIndexOf(float levelF);

    /// 渲染项 / 面片在屏幕像素系的外接矩形（已钳到屏幕内）。渲染项外扩
    /// kItemBoundsSlack 与材质声明的包围盒余量；underlay（阴影）再按 shadowOffset 外扩。
    Math::Rect itemScreenRect(const std::shared_ptr<Transform>& transform, const std::shared_ptr<Material>& material, bool underlay) const;

    Math::Rect quadScreenRect(const BlurQuad& quad) const;

    /// 批次内是否有渲染项与 rect 相交（无 Transform 的项视为相交）。
    bool batchIntersectsRect(const RenderBatch& batch, bool underlay, const Math::Rect& rect) const;

    /// rect 是否落在任一面片的影响范围内（逐面片，不按并块区域的外接矩形）。
    bool intersectsInfluence(const Math::Rect& rect) const;

    /// influence 矩形是否已在上次刷新的范围内（链在该处有有效值）。
    bool isCoveredByRefresh(const Math::Rect& influence) const;

    /// 屏幕像素矩形 → 目标（RT / 链层级）像素系的 scissor（GL 左下原点，向外取整）。
    /// 映射后为空时设为零尺寸 scissor 并返回 false。
    bool applyPixelRectScissor(const Math::Rect& rect, int32_t targetWidth, int32_t targetHeight) const;

    /// 以 src 为源、material 在 dst 上画一次链 pass：每个刷新区域各一个 draw。
    void drawChainPass(const FrameStateSharedPtr& frameState, OffscreenRenderTarget& dst, HwTexture2D src, Material& material,
                       float kawaseOffset, int32_t texelWidth, int32_t texelHeight);

    /// 回到屏幕目标（默认帧缓冲或镜像内容 RT），复位 viewport 与 scissor。
    void restoreScreenTarget(const FrameStateSharedPtr& frameState);

    /// 把一组面片烘焙成平面布局 VBOData（S1 单层级路径的同款顶点格式）。
    static VBODataSharedPtr buildQuadVBOData(const std::vector<const BlurQuad*>& quads, const FrameStateSharedPtr& frameState);

    static constexpr int32_t kNoBoundary = 11;     // displayLayer 域为 [-10,10]，11 = 本帧尚无提交
    static constexpr uint8_t kLevelCount = 3;      // L0 / L1 / L2
    static constexpr uint8_t kMaxLevel = kLevelCount - 1;
    static constexpr float kLevel0MaxRadius = 12.0f; // (0, 12] → L0
    static constexpr float kLevel1MaxRadius = 40.0f; // (12, 40] → L1
    static constexpr size_t kMaxRegions = 8;         // 刷新区域上限，超出退化为单一包围盒

    bool m_enabled = true;
    bool m_disabledByQuality = false; // Off 档引入的关闭，切回时自动恢复
    BackdropBlurQuality m_quality = BackdropBlurQuality::Standard;
    std::vector<BlurQuad> m_quads;
    int32_t m_boundaryLayer = kNoBoundary;
    uint8_t m_maxNeededLevel = 0;

    // ---- 刷新区域与缓存（屏幕像素系）----
    std::vector<BlurRegion> m_regions;         // 本帧面片归并出的区域
    std::vector<Math::Rect> m_quadInfluences;  // 与 m_quads 同序的面片 influence 矩形
    std::vector<Math::Rect> m_refreshRegions;  // 本帧实际刷新的范围（整屏刷新时为单个全屏矩形）
    std::vector<Math::Rect> m_refreshedRects;  // 上次刷新已算过的范围
    bool m_refreshedFullScreen = false;        // 上次刷新是否整屏
    bool m_fullScreenRefresh = false;          // 本帧按整屏刷新
    bool m_forceDirty = true;                  // 强制下一帧重算（首帧 / 重开 / 链重建 / invalidate）
    uint64_t m_lastStructSignature = 0;        // 上次刷新时的结构签名
    uint64_t m_lastContentSignature = 0;       // 上次刷新时的内容签名
    uint64_t m_currentStructSignature = 0;     // 本帧结构签名
    uint64_t m_currentContentSignature = 0;    // 本帧内容签名
    std::unordered_map<const RenderBatch*, uint32_t> m_batchMaskCache; // 本帧批次 ↔ 区域相交缓存
    FrameState* m_passFrameState = nullptr;    // backdrop pass 期间的帧状态（包围盒换算用）
    BackdropBlurStats m_stats;

    // ---- RT 链 ----
    int32_t m_framebufferWidth = 0;
    int32_t m_framebufferHeight = 0;
    std::unique_ptr<OffscreenRenderTarget> m_backdropRT; // 模糊源（½ 分辨率）
    std::vector<ChainLevel> m_levels;                    // kLevelCount 层

    MaterialSharedPtr m_downsampleMaterial;
    MaterialSharedPtr m_kawaseMaterial;
    MaterialSharedPtr m_blurQuadMaterial;

    HwVBO m_passQuadVBO{0};
    VBODataSharedPtr m_passQuadData;
    bool m_passQuadUploaded = false;
    std::array<HwVBO, kLevelCount> m_blurQuadVBOs{};
};
} // namespace morrow

#endif // MORROW_UI_EFFECTS_BACKDROPBLURMANAGER_H
