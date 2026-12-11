//
// BackdropBlurManager — 共享 Kawase 背景模糊链的帧编排器（实现）。
// 设计说明见 BackdropBlurManager.h、docs/road_map/KAWASE_BACKDROP_BLUR_PROPOSAL.md 与
// docs/road_map/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md。
//

#include "ui/effects/BackdropBlurManager.h"
#include "morrow/BatchStatistics.h"
#include "MaterialInternal.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <string>
#include <variant>

#include "morrow/scene3d/FrameState.h"
#include "GPUResourceDomain.h"
#include "GlobalObject.h"
#include "GpuTypes.h"
#include "morrow/OrthographicCamera.h"
#include "base/ScreenBounds.h"
#include "morrow/base/MeshFilter.h"
#include "morrow/base/Transform.h"

namespace morrow {

namespace {
// 与 Material.cpp 同款的哈希混合（本地实现，避免拉入工具头）
void combineHash(uint64_t& seed, uint64_t value) {
    seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U);
}

void combineHashString(uint64_t& seed, const std::string& value) {
    combineHash(seed, std::hash<std::string>{}(value));
}

constexpr uint64_t kHashSeed = 0xcbf29ce484222325ULL;

// 分级余量（Standard 档屏幕像素；LowCost 档基准分辨率减半，×2）。
// 面片输出的影响半径 = 各级 pass 采样足迹沿链累加：L0 8.5 / L1 25.5 / L2 67.5 px。
// influence 取其上界（真实依赖范围）；render 在其上再留安全余量——外扩 ≥ 影响半径
// 即正确：各级 pass 在区域边缘读到的上一级陈旧纹素只污染区域外圈，面片读不到。
// 推导见 docs/road_map/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md §3.4。
constexpr float kInfluenceMargin[3] = {16.0f, 32.0f, 80.0f};
constexpr float kRenderMargin[3] = {32.0f, 64.0f, 128.0f};
// 渲染项屏幕矩形的外扩：吸收亚像素 / 包围盒误差。shader 内顶点位移的超出量由
// 材质的 setBoundsMargin 另行声明。
constexpr float kItemBoundsSlack = 16.0f;

/// 屏幕像素矩形（左上原点）→ 钳到屏幕内
Math::Rect clampToScreen(const Math::Rect& rect, int32_t width, int32_t height) {
    return Math::Rect(std::max(rect.Min.x, 0.0f), std::max(rect.Min.y, 0.0f),
                      std::min(rect.Max.x, static_cast<float>(width)), std::min(rect.Max.y, static_cast<float>(height)));
}

/// 刷新区域面积占屏幕比例（‰）；区域两两不重叠，直接求和
uint32_t regionPermille(const std::vector<Math::Rect>& regions, int32_t width, int32_t height) {
    if (width <= 0 || height <= 0) {
        return 0;
    }
    double area = 0.0;
    for (const auto& region : regions) {
        area += static_cast<double>(std::max(0.0f, region.GetWidth())) * static_cast<double>(std::max(0.0f, region.GetHeight()));
    }
    const double permille = area / (static_cast<double>(width) * static_cast<double>(height)) * 1000.0;
    return static_cast<uint32_t>(std::min(1000.0, permille + 0.5));
}
}  // namespace

// out-of-line 单例（见头文件注释）：跨 exe/DLL 边界只有这一份实例
BackdropBlurManager& BackdropBlurManager::getInstance() {
    static BackdropBlurManager instance;
    return instance;
}

void BackdropBlurManager::setEnabled(bool enabled) {
    if (m_enabled == enabled) {
        return;
    }
    m_enabled = enabled;
    if (enabled) {
        // 手动开启视为覆盖 Off 档；重开后 RT 内容可能已过期，缓存失效
        m_disabledByQuality = false;
        m_forceDirty = true;
    }
    // 关闭：RT 链短暂保留以便快速重开（§5.7），内容待重开时强制重算
    REQUESTRENDER;
}

bool BackdropBlurManager::isEnabled() const {
    return m_enabled;
}

void BackdropBlurManager::setQuality(BackdropBlurQuality quality) {
    if (m_quality == quality) {
        return;
    }
    const bool switchingFromOff = (m_quality == BackdropBlurQuality::Off);
    m_quality = quality;

    if (quality == BackdropBlurQuality::Off) {
        if (m_enabled) {
            m_disabledByQuality = true; // 记录关闭由档位引入，切回时自动恢复
            setEnabled(false);
        }
        return;
    }
    // Standard ↔ LowCost：基准分辨率体系变化，释放 RT 链待懒重建；
    // 释放命令经渲染命令流按序执行（天然晚于在飞帧的采样），等价安全回收
    releaseChainResources();
    if (switchingFromOff && m_disabledByQuality) {
        setEnabled(true); // releaseChainResources 已置强制脏，重开即全量重算
    } else {
        REQUESTRENDER;
    }
}

BackdropBlurQuality BackdropBlurManager::getQuality() const {
    return m_quality;
}

void BackdropBlurManager::submitQuad(const Matrix4& worldMatrix, const Vector2& size, float rounding, const Vector4& tint, float levelF, int32_t displayLayer,
                                     const ClipRect& clipRect) {
    BlurQuad quad;
    quad.worldMatrix = worldMatrix;
    quad.size = size;
    quad.rounding = rounding;
    quad.tint = tint;
    quad.level = std::min(std::max(levelF, 0.0f), static_cast<float>(kMaxLevel));
    quad.displayLayer = displayLayer;
    quad.clipRect = clipRect;
    // 链需跑到能供采样该面片的最高层级（含双层插值的高一层）
    m_maxNeededLevel = std::max(m_maxNeededLevel, levelIndexOf(quad.level));
    m_boundaryLayer = std::min(m_boundaryLayer, displayLayer);
    m_quads.push_back(quad);
}

bool BackdropBlurManager::isFrameActive() const {
    return m_enabled && !m_quads.empty();
}

int32_t BackdropBlurManager::getBoundaryLayer() const {
    return m_boundaryLayer;
}

uint8_t BackdropBlurManager::quantizeRadius(float blurRadius) {
    if (blurRadius <= kLevel0MaxRadius) {
        return 0;
    }
    if (blurRadius <= kLevel1MaxRadius) {
        return 1;
    }
    return 2;
}

uint8_t BackdropBlurManager::levelIndexOf(float levelF) {
    const float clamped = std::min(std::max(levelF, 0.0f), static_cast<float>(kMaxLevel));
    const auto level = static_cast<int>(std::ceil(clamped - 1e-4f));
    return static_cast<uint8_t>(std::min(level, static_cast<int>(kMaxLevel)));
}

// ---------------------------------------------------------------------------
// 刷新区域与判脏
// ---------------------------------------------------------------------------
Math::Rect BackdropBlurManager::quadScreenRect(const BlurQuad& quad) const {
    // 与 buildQuadVBOData 同序的四个世界角点 → 像素系外接矩形
    const float halfW = quad.size.x * 0.5f;
    const float halfH = quad.size.y * 0.5f;
    const Vector2 corners[4] = {
        Vector2(-halfW, halfH),
        Vector2(halfW, halfH),
        Vector2(halfW, -halfH),
        Vector2(-halfW, -halfH),
    };
    float minX = std::numeric_limits<float>::max();
    float minY = std::numeric_limits<float>::max();
    float maxX = std::numeric_limits<float>::lowest();
    float maxY = std::numeric_limits<float>::lowest();
    for (const auto& corner : corners) {
        Vector3 world(corner.x, corner.y, 0.0f);
        world.apply(quad.worldMatrix);
        minX = std::min(minX, world.x);
        minY = std::min(minY, world.y);
        maxX = std::max(maxX, world.x);
        maxY = std::max(maxY, world.y);
    }
    return clampToScreen(worldBoundsToScreen(Math::Rect(minX, minY, maxX, maxY),
                                             Vector3(static_cast<float>(m_framebufferWidth), static_cast<float>(m_framebufferHeight), 0.0f)),
                         m_framebufferWidth, m_framebufferHeight);
}

void BackdropBlurManager::computeRegions() {
    m_regions.clear();
    m_quadInfluences.clear();
    m_quadInfluences.reserve(m_quads.size());
    // LowCost 档基准分辨率减半，同样的屏幕像素外扩对应更大的模糊半径，余量 ×2
    const float marginScale = (m_quality == BackdropBlurQuality::LowCost) ? 2.0f : 1.0f;

    for (const auto& quad : m_quads) {
        const Math::Rect rect = quadScreenRect(quad);
        if (rect.GetWidth() <= 0.0f || rect.GetHeight() <= 0.0f) {
            m_quadInfluences.emplace_back(0.0f, 0.0f, 0.0f, 0.0f); // 屏外面片：不产生区域
            continue;
        }
        const auto level = levelIndexOf(quad.level);
        Math::Rect influence = rect;
        influence.Expand(kInfluenceMargin[level] * marginScale);
        m_quadInfluences.push_back(clampToScreen(influence, m_framebufferWidth, m_framebufferHeight));

        // 并入已有区域：除与某区域重叠除并入外，被它连通起来的区域也要并成一体
        //（render 并入后变大，需从头重扫）
        Math::Rect render = rect;
        render.Expand(kRenderMargin[level] * marginScale);
        render = clampToScreen(render, m_framebufferWidth, m_framebufferHeight);
        for (size_t r = 0; r < m_regions.size();) {
            if (m_regions[r].Overlaps(render)) {
                render.Add(m_regions[r]);
                m_regions.erase(m_regions.begin() + static_cast<std::ptrdiff_t>(r));
                r = 0;
            } else {
                ++r;
            }
        }
        m_regions.push_back(render);
    }

    if (m_regions.size() > kMaxRegions) {
        Math::Rect all = m_regions.front();
        for (size_t r = 1; r < m_regions.size(); ++r) {
            all.Add(m_regions[r]);
        }
        m_regions.clear();
        m_regions.push_back(all);
    }
}

Math::Rect BackdropBlurManager::itemScreenRect(const std::shared_ptr<Transform>& transform, const std::shared_ptr<Material>& material, bool underlay) const {
    Math::Rect rect = worldBoundsToScreen(
        transformWorldBounds(transform),
        Vector3(static_cast<float>(m_framebufferWidth), static_cast<float>(m_framebufferHeight), 0.0f));
    rect.Expand(kItemBoundsSlack + (material ? material->getBoundsMargin() : 0.0f));
    if (underlay && material) {
        // 阴影面片在 shader 内按 shadowOffset 平移（shadow.vert），外扩偏移量
        const VectorVariant shadowOffset = material->getVector("shadowOffset");
        if (const auto* offset = std::get_if<Vector2>(&shadowOffset)) {
            rect.Expand(Vector2(std::abs(offset->x), std::abs(offset->y)));
        }
    }
    return rect;
}

bool BackdropBlurManager::intersectsInfluence(const Math::Rect& rect) const {
    // 逐面片的影响区，而不是并块区域的外接矩形：外接矩形会罩住面片之间并不在
    // 任何影响范围内的空档，按它判会让落在那里的视频换帧白白触发重算
    for (const auto& influence : m_quadInfluences) {
        if (influence.GetWidth() <= 0.0f || influence.GetHeight() <= 0.0f) {
            continue; // 屏外面片没有影响区
        }
        if (influence.Overlaps(rect)) {
            return true;
        }
    }
    return false;
}

bool BackdropBlurManager::isCoveredByRefresh(const Math::Rect& influence) const {
    // 屏外面片没有可见输出，无需覆盖
    if (influence.GetWidth() <= 0.0f || influence.GetHeight() <= 0.0f) {
        return true;
    }
    if (m_refreshedFullScreen) {
        return true;
    }
    for (const auto& refreshed : m_refreshedRects) {
        if (refreshed.Contains(influence)) {
            return true;
        }
    }
    return false;
}

bool BackdropBlurManager::computeFrameDirty(const std::vector<RenderBatch>& batches) {
    // ① 结构签名：backdrop 段会画出不同像素的全部来源（纹理内容修订号除外）
    //   帧参数（分辨率 / 清屏色 / 分段边界 / 档位）
    //   批次结构（层数 / underlay / shader 与裁剪区 / 项数——Widget 增删与重排）
    //   逐项内容（Transform 世界矩阵版本 → 位移动画；材质 uniform 修订 → 颜色 /
    //   alpha 动画、换 shader、int array；批次兼容性哈希 → shader / 管线状态 /
    //   纹理绑定身份；Mesh 身份 + 数据修订 → 文本 / UV / 几何变化）
    uint64_t structSignature = kHashSeed;
    combineHash(structSignature, static_cast<uint64_t>(m_framebufferWidth));
    combineHash(structSignature, static_cast<uint64_t>(m_framebufferHeight));
    combineHash(structSignature, static_cast<uint64_t>(m_boundaryLayer));
    combineHash(structSignature, static_cast<uint64_t>(m_quality));
    if (m_passFrameState) {
        const Vector4& clear = m_passFrameState->clearColor;
        combineHash(structSignature, static_cast<uint64_t>(std::lround(clear.x * 255.0f)));
        combineHash(structSignature, static_cast<uint64_t>(std::lround(clear.y * 255.0f)));
        combineHash(structSignature, static_cast<uint64_t>(std::lround(clear.z * 255.0f)));
        combineHash(structSignature, static_cast<uint64_t>(std::lround(clear.w * 255.0f)));
    }

    // ② 内容签名：仅"落在面片影响区内"的带纹理项的纹理内容修订号。同一 Texture
    //   逐帧提交新内容（视频）时签名变化；不在任何玻璃下的视频换帧不触发重算
    uint64_t contentSignature = kHashSeed;
    combineHash(contentSignature, static_cast<uint64_t>(m_regions.size()));

    for (const auto& batch : batches) {
        // underlay 恒属 backdrop 段；普通批次按边界过滤
        if (!(batch.isUnderlay || batch.displayLayer < m_boundaryLayer)) {
            continue;
        }
        combineHash(structSignature, static_cast<uint64_t>(batch.displayLayer));
        combineHash(structSignature, batch.isUnderlay ? 1U : 0U);
        // 批次自身的绘制状态：换 shader、裁剪区变化（子项不动的揭示 / 收起）
        combineHashString(structSignature, batch.shaderName);
        combineHash(structSignature, batch.clipRect.enabled ? 1U : 0U);
        combineHash(structSignature, static_cast<uint64_t>(static_cast<int64_t>(std::llround(batch.clipRect.left))));
        combineHash(structSignature, static_cast<uint64_t>(static_cast<int64_t>(std::llround(batch.clipRect.top))));
        combineHash(structSignature, static_cast<uint64_t>(static_cast<int64_t>(std::llround(batch.clipRect.right))));
        combineHash(structSignature, static_cast<uint64_t>(static_cast<int64_t>(std::llround(batch.clipRect.bottom))));
        combineHash(structSignature, static_cast<uint64_t>(batch.materials.size()));
        for (size_t i = 0; i < batch.materials.size(); ++i) {
            const auto& transform = batch.transforms[i];
            const auto& material = batch.materials[i];
            if (transform) {
                combineHash(structSignature, transform->getWorldVersion());
            }
            if (material) {
                // 结构签名只管"谁在画、怎么画"：uniform 修订 + shader / 管线状态 /
                // 纹理绑定身份，纹理内容换帧不计入
                combineHash(structSignature, material->getUniformRevision());
                combineHash(structSignature, material->getBatchCompatibilityHash());
                if (material->hasTextures() && transform &&
                    intersectsInfluence(itemScreenRect(transform, material, batch.isUnderlay))) {
                    combineHash(contentSignature, material->getTextureContentSignature());
                }
            }
            if (i < batch.meshFilters.size() && batch.meshFilters[i]) {
                // Mesh 身份 + 数据修订（顶点数不变但 UV / 几何变了也能识别）
                const auto mesh = batch.meshFilters[i]->getMesh();
                combineHash(structSignature, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(mesh.get())));
                combineHash(structSignature, batch.meshFilters[i]->getGeometryRevision());
            }
        }
    }
    m_currentStructSignature = structSignature;
    m_currentContentSignature = contentSignature;

    m_fullScreenRefresh = false;
    if (m_forceDirty || structSignature != m_lastStructSignature || contentSignature != m_lastContentSignature) {
        return true;
    }
    // 内容未变但面片移出了已算区域：链在该处没有有效值。整屏刷新一次，之后面片
    // 无论滑到哪里都被覆盖（有界：内容不变时至多触发一次）
    for (const auto& influence : m_quadInfluences) {
        if (!isCoveredByRefresh(influence)) {
            m_fullScreenRefresh = true;
            return true;
        }
    }
    return false;
}

bool BackdropBlurManager::batchIntersectsRect(const RenderBatch& batch, bool underlay, const Math::Rect& rect) const {
    for (size_t i = 0; i < batch.materials.size(); ++i) {
        const auto& transform = batch.transforms[i];
        if (!transform) {
            return true; // 无 Transform 的项无法估算包围盒，保守视为相交
        }
        if (itemScreenRect(transform, batch.materials[i], underlay).Overlaps(rect)) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// 帧编排
// ---------------------------------------------------------------------------
bool BackdropBlurManager::beginBackdropPass(const FrameStateSharedPtr& frameState, const std::vector<RenderBatch>& batches) {
    m_refreshRegions.clear();
    m_batchMaskCache.clear();
    m_passFrameState = nullptr;
    if (!isFrameActive() || !frameState) {
        return false;
    }
    ensureResources(frameState->framebufferWidth, frameState->framebufferHeight);
    if (!m_backdropRT || !m_backdropRT->getRenderTarget().isValid() || m_levels.size() < kLevelCount) {
        return false;
    }

    m_passFrameState = frameState.get();
    computeRegions();
    if (!computeFrameDirty(batches)) {
        return false; // 缓存命中：不绑定、不清屏，面片沿用上一帧的链纹理
    }
    if (m_regions.empty()) {
        // 面片全部在屏外：没有可刷新的区域，只记录签名
        m_lastStructSignature = m_currentStructSignature;
        m_lastContentSignature = m_currentContentSignature;
        m_forceDirty = false;
        m_refreshedRects.clear();
        m_refreshedFullScreen = false;
        m_passFrameState = nullptr;
        return false;
    }

    if (m_fullScreenRefresh) {
        m_refreshRegions.assign(1, Math::Rect(0.0f, 0.0f, static_cast<float>(m_framebufferWidth), static_cast<float>(m_framebufferHeight)));
    } else {
        m_refreshRegions.reserve(m_regions.size());
        for (const auto& region : m_regions) {
            m_refreshRegions.push_back(region);
        }
    }
    m_batchMaskCache.reserve(batches.size());

    // 绑定 backdrop RT，只在本帧刷新区域内清屏（与窗口同色；区域外沿用陈旧内容）
    RENDERINGTHREAD->bindRenderTarget(m_backdropRT->getRenderTarget());
    const Vector4& clear = frameState->clearColor;
    RENDERINGTHREAD->setClearColor(clear.x, clear.y, clear.z, clear.w);
    const int32_t rtWidth = m_backdropRT->getWidth();
    const int32_t rtHeight = m_backdropRT->getHeight();
    for (const auto& region : m_refreshRegions) {
        applyPixelRectScissor(region, rtWidth, rtHeight);
        RENDERINGTHREAD->clear();
    }
    return true;
}

uint32_t BackdropBlurManager::regionMaskForBatch(const RenderBatch& batch) {
    const auto cached = m_batchMaskCache.find(&batch);
    if (cached != m_batchMaskCache.end()) {
        return cached->second;
    }
    uint32_t mask = 0;
    for (size_t r = 0; r < m_refreshRegions.size(); ++r) {
        // 整屏刷新：全部相交，免算包围盒
        if (m_fullScreenRefresh || batchIntersectsRect(batch, batch.isUnderlay, m_refreshRegions[r])) {
            mask |= (1u << r);
        }
    }
    m_batchMaskCache.emplace(&batch, mask);
    return mask;
}

bool BackdropBlurManager::applyRegionClip(const ClipRect& clipRect, size_t regionIndex) {
    const Math::Rect& region = m_refreshRegions[regionIndex];
    const ClipRect visible = clipRect.intersected(ClipRect::fromBounds(region.Min.x, region.Min.y, region.Max.x, region.Max.y));
    return applyPixelRectScissor(Math::Rect(visible.left, visible.top, visible.right, visible.bottom),
                                 m_backdropRT->getWidth(), m_backdropRT->getHeight());
}

bool BackdropBlurManager::applyPixelRectScissor(const Math::Rect& rect, int32_t targetWidth, int32_t targetHeight) const {
    int32_t left = 0;
    int32_t top = 0;
    int32_t width = 0;
    int32_t height = 0;
    if (m_passFrameState && m_framebufferWidth > 0 && m_framebufferHeight > 0 && targetWidth > 0 && targetHeight > 0) {
        // 屏幕像素 → 目标像素（RT 为 ½ 分辨率时即缩放一半），向外取整保证覆盖
        const float scaleX = static_cast<float>(targetWidth) / static_cast<float>(m_framebufferWidth);
        const float scaleY = static_cast<float>(targetHeight) / static_cast<float>(m_framebufferHeight);
        const int32_t right = std::clamp(static_cast<int32_t>(std::ceil(rect.Max.x * scaleX)), 0, targetWidth);
        const int32_t bottom = std::clamp(static_cast<int32_t>(std::ceil(rect.Max.y * scaleY)), 0, targetHeight);
        left = std::clamp(static_cast<int32_t>(std::floor(rect.Min.x * scaleX)), 0, targetWidth);
        top = std::clamp(static_cast<int32_t>(std::floor(rect.Min.y * scaleY)), 0, targetHeight);
        width = std::max(0, right - left);
        height = std::max(0, bottom - top);
    }
    // 像素系（左上原点）→ GL 左下原点；空矩形设零尺寸 scissor（随后的 clear 不清任何像素）
    RENDERINGTHREAD->setScissorRect(true, left, targetHeight - top - height, width, height);
    return width > 0 && height > 0;
}

void BackdropBlurManager::endBackdropPass(const FrameStateSharedPtr& frameState) {
    if (!frameState || !m_backdropRT || m_levels.size() < kLevelCount) {
        restoreScreenTarget(frameState);
        m_passFrameState = nullptr;
        return;
    }

    // 结束 backdrop RT 段（MSAA 时在 unbind 内 resolve）
    RENDERINGTHREAD->unbindRenderTarget();

    // 阶段 3b：逐级 kawase 至本帧最大所需层级（无大半径面片时低层级整段跳过，
    // §5.2 分级的成本随实际用量走）。backdrop RT 为 ½ 分辨率：Standard 档下它
    // 恰为 L0 的基准分辨率，L0 免降采样直接 kawase；LowCost 档 L0 在 1/4，照常降采样
    HwTexture2D source = m_backdropRT->getColorTexture();
    int32_t sourceWidth = m_backdropRT->getWidth();
    int32_t sourceHeight = m_backdropRT->getHeight();
    for (uint8_t level = 0; level <= m_maxNeededLevel && level < kLevelCount; ++level) {
        const auto& chain = m_levels[level];
        const int32_t width = chain.downsampledRT->getWidth();
        const int32_t height = chain.downsampledRT->getHeight();
        if (width != sourceWidth || height != sourceHeight) {
            drawChainPass(frameState, *chain.downsampledRT, source, *m_downsampleMaterial, 0.0f, sourceWidth, sourceHeight);
            source = chain.downsampledRT->getColorTexture();
            sourceWidth = width;
            sourceHeight = height;
        }
        drawChainPass(frameState, *chain.blurredRT, source, *m_kawaseMaterial, static_cast<float>(level) + 0.5f, sourceWidth, sourceHeight);
        source = chain.blurredRT->getColorTexture();
        sourceWidth = width;
        sourceHeight = height;
    }
    restoreScreenTarget(frameState);

    // 本帧算过的范围即链的有效区域；签名对应本帧内容，clean 帧沿用
    m_refreshedFullScreen = m_fullScreenRefresh;
    m_refreshedRects = m_fullScreenRefresh ? std::vector<Math::Rect>() : m_refreshRegions;
    m_lastStructSignature = m_currentStructSignature;
    m_lastContentSignature = m_currentContentSignature;
    m_forceDirty = false;

    ++m_stats.chainFrames;
    m_stats.lastRegionPermille = m_fullScreenRefresh
                                     ? 1000u
                                     : regionPermille(m_refreshRegions, m_framebufferWidth, m_framebufferHeight);
    if (m_fullScreenRefresh) {
        ++m_stats.fullScreenRefreshes;
    }
    m_passFrameState = nullptr;
}

void BackdropBlurManager::restoreScreenTarget(const FrameStateSharedPtr& frameState) {
    if (!frameState) {
        return;
    }
    // 回到屏幕目标：默认帧缓冲，或多屏镜像模式的内容 RT——unbindRenderTarget
    // 固定回 FBO 0，镜像模式下会把后续绘制画错目标。
    // viewport 必须显式复位：设备侧的 viewport 恢复是"单槽保存"而非栈，链上多次
    // bind 后 unbind 恢复的是上一级 RT 尺寸的 viewport，不复位的话直绘背景 /
    // 面片 / 前景批次会画进左下四分之一屏幕。
    if (frameState->screenRenderTarget.isValid()) {
        RENDERINGTHREAD->bindRenderTarget(frameState->screenRenderTarget);
    } else {
        RENDERINGTHREAD->unbindRenderTarget();
    }
    RENDERINGTHREAD->setViewPort(0, 0, frameState->framebufferWidth, frameState->framebufferHeight);
    RENDERINGTHREAD->setScissorRect(false, 0, 0, 0, 0);
}

void BackdropBlurManager::invalidate() {
    m_forceDirty = true;
    REQUESTRENDER;
}

void BackdropBlurManager::endFrame() {
    if (isFrameActive()) {
        ++m_stats.renderedFrames;
    }
    m_quads.clear();
    m_boundaryLayer = kNoBoundary;
    m_maxNeededLevel = 0;
    m_passFrameState = nullptr;
}

void BackdropBlurManager::destroy() {
    releaseChainResources();

    if (m_passQuadVBO.isValid()) {
        GPUResourceDomain::current().deleteVBO(m_passQuadVBO);
        m_passQuadVBO = HwVBO{0};
        m_passQuadUploaded = false;
    }
    m_downsampleMaterial.reset();
    m_kawaseMaterial.reset();
    m_blurQuadMaterial.reset();
    m_passQuadData.reset();
    m_quads.clear();
    m_regions.clear();
    m_quadInfluences.clear();
    m_refreshRegions.clear();
    m_refreshedRects.clear();
    m_refreshedFullScreen = false;
    m_batchMaskCache.clear();
}

// ---------------------------------------------------------------------------
// 内部实现
// ---------------------------------------------------------------------------

void BackdropBlurManager::ensureResources(int32_t framebufferWidth, int32_t framebufferHeight) {
    // 链基准分辨率：Standard = 1/2，LowCost = 1/4（§5.7 档位）。链上层级逐级
    // 减半（Standard → 1/2、1/4、1/8；LowCost → 1/4、1/8、1/16）。模糊强度
    // 只由链层级尺寸决定。
    const int32_t baseShift = (m_quality == BackdropBlurQuality::LowCost) ? 2 : 1;
    // backdrop RT 固定 ½ 分辨率：屏幕背景直绘、不再经 RT 回屏，它只作链的模糊源
    const int32_t backdropWidth = std::max(1, framebufferWidth >> 1);
    const int32_t backdropHeight = std::max(1, framebufferHeight >> 1);

    if (!m_backdropRT || m_levels.size() < kLevelCount) {
        m_backdropRT = std::make_unique<OffscreenRenderTarget>();
        m_backdropRT->create(backdropWidth, backdropHeight);
        m_levels.clear();
        m_levels.reserve(kLevelCount);
        for (uint8_t level = 0; level < kLevelCount; ++level) {
            const int32_t width = std::max(1, framebufferWidth >> (baseShift + level));
            const int32_t height = std::max(1, framebufferHeight >> (baseShift + level));
            ChainLevel& chain = m_levels.emplace_back();
            chain.downsampledRT = std::make_unique<OffscreenRenderTarget>();
            chain.blurredRT = std::make_unique<OffscreenRenderTarget>();
            chain.downsampledRT->create(width, height);
            chain.blurredRT->create(width, height);
        }

        m_downsampleMaterial = Material::create("backdrop_downsample");
        m_downsampleMaterial->setBlendEnabled(false);
        m_kawaseMaterial = Material::create("backdrop_kawase");
        m_kawaseMaterial->setBlendEnabled(false);
        // 模糊面片保持默认管线状态（标准 alpha 混合）
        m_blurQuadMaterial = Material::create("backdrop");

        buildPassQuad();
    } else if (backdropWidth != m_backdropRT->getWidth() || backdropHeight != m_backdropRT->getHeight()) {
        // 窗口 resize：RT 链重建，区域全部失效
        m_backdropRT->resize(backdropWidth, backdropHeight);
        for (uint8_t level = 0; level < kLevelCount; ++level) {
            const int32_t width = std::max(1, framebufferWidth >> (baseShift + level));
            const int32_t height = std::max(1, framebufferHeight >> (baseShift + level));
            m_levels[level].downsampledRT->resize(width, height);
            m_levels[level].blurredRT->resize(width, height);
        }
        m_forceDirty = true;
        m_refreshedRects.clear();
        m_refreshedFullScreen = false;
    }
    m_framebufferWidth = framebufferWidth;
    m_framebufferHeight = framebufferHeight;
}

void BackdropBlurManager::releaseChainResources() {
    if (m_backdropRT) {
        m_backdropRT->destroy();
    }
    for (auto& level : m_levels) {
        if (level.downsampledRT) {
            level.downsampledRT->destroy();
        }
        if (level.blurredRT) {
            level.blurredRT->destroy();
        }
    }
    m_backdropRT.reset();
    m_levels.clear();

    for (auto& vbo : m_blurQuadVBOs) {
        if (vbo.isValid()) {
            GPUResourceDomain::current().deleteVBO(vbo);
            vbo = HwVBO{0};
        }
    }
    m_forceDirty = true; // 强制下一帧重算
    m_refreshedRects.clear();
    m_refreshedFullScreen = false;
    m_framebufferWidth = m_framebufferHeight = 0;
}

void BackdropBlurManager::buildPassQuad() {
    // 裁剪空间全屏四边形，顶点顺序与 UV 朝向沿用 MR3DSceneView 显示面片约定：
    // NDC (-1,+1) 为屏幕左上 ↔ 纹理 V=1（GL 纹理原点在左下）
    auto vboData = std::make_shared<VBOData>();
    vboData->vertexCount = 4;
    vboData->indexCount = 6;
    vboData->drawMode = PrimitiveType::TRIANGLES;

    const Vector3 positions[4] = {
        Vector3(-1.0f, 1.0f, 0.0f),
        Vector3(1.0f, 1.0f, 0.0f),
        Vector3(1.0f, -1.0f, 0.0f),
        Vector3(-1.0f, -1.0f, 0.0f),
    };
    const Vector2 uvs[4] = {
        Vector2(0.0f, 1.0f),
        Vector2(1.0f, 1.0f),
        Vector2(1.0f, 0.0f),
        Vector2(0.0f, 0.0f),
    };
    const uint32_t indices[6] = {0, 1, 2, 0, 2, 3};

    const size_t posSize = 4 * sizeof(Vector3);
    const size_t uvSize = 4 * sizeof(Vector2);
    vboData->vertexData.resize(posSize + uvSize);
    vboData->attributes.push_back({VertexAttributeType::Position, 0, sizeof(Vector3)});
    vboData->attributes.push_back({VertexAttributeType::UV, posSize, sizeof(Vector2)});
    for (int i = 0; i < 4; ++i) {
        auto* p = reinterpret_cast<Vector3*>(vboData->vertexData.data() + i * sizeof(Vector3));
        *p = positions[i];
        auto* uv = reinterpret_cast<Vector2*>(vboData->vertexData.data() + posSize + i * sizeof(Vector2));
        *uv = uvs[i];
    }
    vboData->indices.assign(indices, indices + 6);
    m_passQuadData = std::move(vboData);
}

void BackdropBlurManager::drawChainPass(const FrameStateSharedPtr& frameState, OffscreenRenderTarget& dst, HwTexture2D src, Material& material,
                                        float kawaseOffset, int32_t texelWidth, int32_t texelHeight) {
    RENDERINGTHREAD->bindRenderTarget(dst.getRenderTarget());
    RENDERINGTHREAD->useTexture2D(src, 0);

    material.setInt("texture", 0);
    // u_texel 为采样源分辨率的倒数（downsample 用源 RT 尺寸，kawase 用层级尺寸）
    material.setVector("texel", Vector2(1.0f / static_cast<float>(std::max(1, texelWidth)), 1.0f / static_cast<float>(std::max(1, texelHeight))));
    material.setFloat("offset", kawaseOffset); // downsample 无 u_offset 声明，驱动侧忽略
    material.apply(); // 先 apply 确保 shader 已构建（updateVBO 依赖有效 program 定位属性）

    if (!m_passQuadVBO.isValid()) {
        m_passQuadVBO = RENDERINGTHREAD->createVBO();
    }
    if (!m_passQuadUploaded) {
        RENDERINGTHREAD->updateVBO(MaterialInternal::shader(material), m_passQuadVBO, m_passQuadData);
        m_passQuadUploaded = true;
    }

    // 每个刷新区域各画一次：区域外沿用上一帧的链纹理（面片按余量推导读不到）
    const int32_t width = dst.getWidth();
    const int32_t height = dst.getHeight();
    for (const auto& region : m_refreshRegions) {
        applyPixelRectScissor(region, width, height);
        RENDERINGTHREAD->drawVBO(m_passQuadVBO, 1);
        frameState->drawCallCount++;
        frameState->batchStatistics->backdropDrawCallCount++;
    }
}

void BackdropBlurManager::renderBlurQuads(const FrameStateSharedPtr& frameState) {
    // RT 链未就绪（创建失败）时无链纹理可采样：退化为不画面片，屏幕路径照常
    if (m_quads.empty() || m_levels.size() < kLevelCount) {
        return;
    }
    auto& statistics = *frameState->batchStatistics;
    statistics.backdropQuadCount = static_cast<uint32_t>(m_quads.size());

    // 分组（§5.3 ≤ 3 批 + S3 扩展）：键 = (低层级, 高层级, clipRect)。
    // 整数 levelF → 单层组（高=低）；带小数 → 相邻层级对的双层插值组；
    // 不同 clipRect 独立分组并施加 scissor。组内面片仍合并为 1 个 draw。
    struct QuadGroup {
        uint8_t baseLevel = 0;
        uint8_t nextLevel = 0; // == baseLevel 表示单层
        ClipRect clipRect;
        std::vector<const BlurQuad*> quads;
    };
    std::vector<QuadGroup> groups;
    for (const auto& quad : m_quads) {
        const float clamped = std::min(std::max(quad.level, 0.0f), static_cast<float>(kMaxLevel));
        const auto base = static_cast<uint8_t>(clamped);
        const float fraction = clamped - static_cast<float>(base);
        const uint8_t next = (fraction > 1e-4f && base < kMaxLevel) ? static_cast<uint8_t>(base + 1) : base;
        QuadGroup* target = nullptr;
        for (auto& group : groups) {
            if (group.baseLevel == base && group.nextLevel == next && group.clipRect == quad.clipRect) {
                target = &group;
                break;
            }
        }
        if (!target) {
            groups.push_back(QuadGroup{base, next, quad.clipRect, {}});
            target = &groups.back();
        }
        target->quads.push_back(&quad);
    }

    for (const auto& group : groups) {
        // 裁剪（S3 专项）：与 BatchManager::applyClipRect 同款 GL Y 翻转换算，
        // 模糊面片不进通用批次，需要在这里显式施加
        if (group.clipRect.enabled && !group.clipRect.empty()) {
            const int32_t left = std::max(0, static_cast<int32_t>(std::floor(group.clipRect.left)));
            const int32_t top = std::max(0, static_cast<int32_t>(std::floor(group.clipRect.top)));
            const int32_t right = std::min(frameState->framebufferWidth, static_cast<int32_t>(std::ceil(group.clipRect.right)));
            const int32_t bottom = std::min(frameState->framebufferHeight, static_cast<int32_t>(std::ceil(group.clipRect.bottom)));
            const int32_t width = std::max(0, right - left);
            const int32_t height = std::max(0, bottom - top);
            const int32_t glY = std::max(0, frameState->framebufferHeight - bottom);
            RENDERINGTHREAD->setScissorRect(width > 0 && height > 0, left, glY, width, height);
        } else {
            RENDERINGTHREAD->setScissorRect(false, 0, 0, 0, 0);
        }

        auto vboData = buildQuadVBOData(group.quads, frameState);
        if (!m_blurQuadVBOs[group.baseLevel].isValid()) {
            m_blurQuadVBOs[group.baseLevel] = RENDERINGTHREAD->createVBO();
        }
        HwTexture2D baseTexture = m_levels[group.baseLevel].blurredRT->getColorTexture();
        HwTexture2D nextTexture = (group.nextLevel != group.baseLevel) ? m_levels[group.nextLevel].blurredRT->getColorTexture() : baseTexture;
        RENDERINGTHREAD->useTexture2D(baseTexture, 0);
        RENDERINGTHREAD->useTexture2D(nextTexture, 1);
        m_blurQuadMaterial->setInt("texture", 0);
        m_blurQuadMaterial->setInt("textureNext", 1); // 单层时绑定同纹理，采样结果不被引用
        m_blurQuadMaterial->setVector("texel", Vector2(1.0f / static_cast<float>(m_levels[group.baseLevel].blurredRT->getWidth()),
                                                       1.0f / static_cast<float>(m_levels[group.baseLevel].blurredRT->getHeight())));
        m_blurQuadMaterial->setVector("texelNext", Vector2(1.0f / static_cast<float>(m_levels[group.nextLevel].blurredRT->getWidth()),
                                                           1.0f / static_cast<float>(m_levels[group.nextLevel].blurredRT->getHeight())));
        m_blurQuadMaterial->setMatrix4("projectionView", frameState->camera->getProjectionView());
        m_blurQuadMaterial->apply();
        RENDERINGTHREAD->updateVBO(MaterialInternal::shader(*m_blurQuadMaterial), m_blurQuadVBOs[group.baseLevel], vboData);
        RENDERINGTHREAD->drawVBO(m_blurQuadVBOs[group.baseLevel], 1);
        frameState->drawCallCount++;
        statistics.backdropDrawCallCount++;
    }
    RENDERINGTHREAD->setScissorRect(false, 0, 0, 0, 0);
}

VBODataSharedPtr BackdropBlurManager::buildQuadVBOData(const std::vector<const BlurQuad*>& quads, const FrameStateSharedPtr& frameState) {
    // 世界坐标 → 链采样 UV（提案 §5.1）：UI 世界空间以屏幕中心为原点、
    // Y 向上，与 GL 纹理 V 轴同向，故 v = (worldY + H/2) / H。屏幕外越界的
    // UV 由链纹理的 CLAMP_TO_EDGE 兜底（S2 边缘 clamp 采样）。
    const float halfScreenW = frameState->framebufferWidth * 0.5f;
    const float halfScreenH = frameState->framebufferHeight * 0.5f;
    const float invScreenW = 1.0f / static_cast<float>(frameState->framebufferWidth);
    const float invScreenH = 1.0f / static_cast<float>(frameState->framebufferHeight);

    // 每面片 4 顶点，属性平面布局（与设备端 glVertexAttribPointer stride=0 约定一致）：
    //   Position = 世界空间角点；UV = 链采样 UV；Normal = (objX, objY, rounding)；
    //   Tangent = (displaySize.x, displaySize.y, 0, 双层插值因子)；Color = tint。
    const uint32_t vertexCount = static_cast<uint32_t>(quads.size()) * 4;
    // 从回收池获取或新建 VBOData（GPU Fence 完成后回池）：每帧新建会使
    // 回收池只进不出、对象数随帧数无界增长
    auto* pool = RENDERINGTHREAD->getVBODataRecyclePool();
    auto vboData = pool ? pool->acquire() : std::make_shared<VBOData>();
    // 回收池中的 VBOData 可能保留上一次上传的数据，任何路径都必须先清空。
    vboData->reset();
    vboData->vertexCount = vertexCount;
    vboData->indexCount = static_cast<uint32_t>(quads.size()) * 6;
    vboData->drawMode = PrimitiveType::TRIANGLES;

    const size_t posBytes = vertexCount * sizeof(Vector3);
    const size_t colorBytes = vertexCount * sizeof(Vector4);
    const size_t uvBytes = vertexCount * sizeof(Vector2);
    const size_t normalBytes = vertexCount * sizeof(Vector3);
    const size_t tangentBytes = vertexCount * sizeof(Vector4);
    size_t offset = 0;
    vboData->attributes.push_back({VertexAttributeType::Position, offset, sizeof(Vector3)});
    offset += posBytes;
    vboData->attributes.push_back({VertexAttributeType::Color, offset, sizeof(Vector4)});
    offset += colorBytes;
    vboData->attributes.push_back({VertexAttributeType::UV, offset, sizeof(Vector2)});
    offset += uvBytes;
    vboData->attributes.push_back({VertexAttributeType::Normal, offset, sizeof(Vector3)});
    offset += normalBytes;
    vboData->attributes.push_back({VertexAttributeType::Tangent, offset, sizeof(Vector4)});
    vboData->vertexData.resize(offset + tangentBytes);

    auto* positions = reinterpret_cast<Vector3*>(vboData->vertexData.data());
    auto* colors = reinterpret_cast<Vector4*>(vboData->vertexData.data() + posBytes);
    auto* uvs = reinterpret_cast<Vector2*>(vboData->vertexData.data() + posBytes + colorBytes);
    auto* normals = reinterpret_cast<Vector3*>(vboData->vertexData.data() + posBytes + colorBytes + uvBytes);
    auto* tangents = reinterpret_cast<Vector4*>(vboData->vertexData.data() + posBytes + colorBytes + uvBytes + normalBytes);
    vboData->indices.reserve(quads.size() * 6);

    for (size_t q = 0; q < quads.size(); ++q) {
        const BlurQuad& quad = *quads[q];
        const float halfW = quad.size.x * 0.5f;
        const float halfH = quad.size.y * 0.5f;
        // 双层插值因子：levelF 的小数部分（整数层级 → 0）
        const float clampedLevel = std::min(std::max(quad.level, 0.0f), static_cast<float>(kMaxLevel));
        const float blendFactor = clampedLevel - std::floor(clampedLevel);
        // 顶点顺序与 MeshFilter 四边形一致：左上、右上、右下、左下（对象空间 Y 向上）
        const Vector2 corners[4] = {
            Vector2(-halfW, halfH),
            Vector2(halfW, halfH),
            Vector2(halfW, -halfH),
            Vector2(-halfW, -halfH),
        };
        const uint32_t base = static_cast<uint32_t>(q) * 4;
        for (int c = 0; c < 4; ++c) {
            Vector3 world(corners[c].x, corners[c].y, 0.0f);
            world.apply(quad.worldMatrix);
            positions[base + c] = world;
            uvs[base + c] = Vector2((world.x + halfScreenW) * invScreenW, (world.y + halfScreenH) * invScreenH);
            colors[base + c] = quad.tint;
            normals[base + c] = Vector3(corners[c].x, corners[c].y, quad.rounding);
            tangents[base + c] = Vector4(quad.size.x, quad.size.y, 0.0f, blendFactor);
        }
        vboData->indices.push_back(base);
        vboData->indices.push_back(base + 1);
        vboData->indices.push_back(base + 2);
        vboData->indices.push_back(base);
        vboData->indices.push_back(base + 2);
        vboData->indices.push_back(base + 3);
    }
    return vboData;
}
} // namespace morrow
