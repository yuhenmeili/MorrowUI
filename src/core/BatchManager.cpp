//
// Created by 0060328 on 25-10-20.
//

#include "BatchManager.h"

#include <cmath>

#include "BatchDataDefine.h"
#include "MaterialInternal.h"
#include "GlobalObject.h"
#include "morrow/Material.h"
#include "morrow/OrthographicCamera.h"
#include "RenderBatchPool.h"
#include "ui/effects/BackdropBlurManager.h"
#include "ssbo/SSBOFieldBinding.h"
#include "ssbo/SSBOManager.h"
#include "UniformBuffer.h"
#include "VertexArray.h"
#include "base/Component.inl"
#include "morrow/base/MeshFilter.h"
#include "morrow/base/MeshRenderer.h"
#include "morrow/base/Transform.h"
#include "morrow/base/Widget.h"

namespace morrow {
BatchManager::BatchManager() {
    m_ubo = std::make_shared<UniformBuffer>();
}

// ---------------------------------------------------------------------------
// 收集阶段：仅记录，不做合批
// ---------------------------------------------------------------------------
void BatchManager::addRenderable(std::shared_ptr<Material> material,
                                 std::shared_ptr<MeshFilter> meshFilter,
                                 std::shared_ptr<Transform> transform,
                                 const ClipRect& clipRect,
                                 bool underlay) {
    RenderItem item;
    item.material = std::move(material);
    item.meshFilter = std::move(meshFilter);
    item.transform = std::move(transform);
    item.batchKey = createBatchKey(item.material, item.meshFilter);
    item.clipRect = clipRect;
    item.insertionIndex = m_insertionCounter++;

    // 从 Widget 获取 displayLayer（-10 ~ 10）
    if (item.transform) {
        auto* widget = item.transform->getGameObject();
        if (widget) {
            item.displayLayer = widget->getDisplayLayer();
        }
    }
    if (underlay) {
        m_underlayRenderables.push_back(std::move(item));
    } else {
        m_renderables.push_back(std::move(item));
    }
}

// ---------------------------------------------------------------------------
// 渲染阶段：增量检查 → 需要时重建批次 → 渲染
// ---------------------------------------------------------------------------
void BatchManager::renderBatches(std::shared_ptr<FrameState> frameState) {
    auto& statistics = *frameState->batchStatistics;
    statistics.renderItemCount = static_cast<uint32_t>(m_renderables.size());
    if (frameState->ssboManager) {
        frameState->ssboManager->beginSubmission();
    }

    // ---- 增量合批：比较可渲染列表是否与上一帧相同 ----
    if (isRenderableListUnchanged()) {
        ++statistics.cacheHitCount;
    } else {
        ++statistics.cacheMissCount;
        buildBatches(statistics);
        m_batchesDirty = false;
    }

    statistics.batchCount = static_cast<uint32_t>(m_batches.size());

    // ---- 实例 arena 准备：本提交所有 SSBO 批一次性填充 staging、一次上传 ----
    // 批次结构变化时批对象更换，但 arena 是设备级共享缓冲，不随批创建/销毁。
    if (frameState->ssboManager && frameState->isSSBOSupport) {
        auto& ssboManager = *frameState->ssboManager;
        for (auto& batch : m_batches) {
            if (batch.isSSBOShader && batch.materials.size() > 1) {
                ssboManager.appendBatch(batch);
            }
        }
        ssboManager.submitArena();
    }

    // ---- UBO 更新 ----
    m_ubo->update(frameState);
    Matrix4 projectionMatrix = frameState->camera->getProjectionView();
    const uint32_t drawCallsBeforeBatches = frameState->drawCallCount;

    // ---- 渲染所有批次 ----
    // 背景模糊（KAWASE_BACKDROP_BLUR_PROPOSAL.md §5.1；刷新解耦见
    // docs/design/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md）：本帧存在活跃
    // 模糊面片时，边界以下内容属于模糊源。只有链需要重算时（判脏），才把与刷新
    // 区域相交的边界以下批次画进 backdrop RT 并跑链；clean 帧不碰 RT。
    // 屏幕路径与无模糊路径完全一致：背景直绘，模糊面片夹在边界以下与边界以上
    // 批次之间——不再经 backdrop RT 回屏合成，背景（含视频）每帧照常刷新。
    auto& backdropBlur = BackdropBlurManager::getInstance();
    const bool segmented = backdropBlur.isFrameActive();
    const int32_t boundaryLayer = segmented ? backdropBlur.getBoundaryLayer() : 0;

    if (segmented && backdropBlur.beginBackdropPass(frameState, m_batches)) {
        // underlay 恒属 backdrop 段（§8.2）
        for (auto& batch : m_batches) {
            if (batch.isUnderlay || batch.displayLayer < boundaryLayer) {
                renderBatchToBackdrop(frameState, batch, projectionMatrix);
            }
        }
        backdropBlur.endBackdropPass(frameState);
    }

    // ── 屏幕路径 ──
    // underlay（阴影等底层效果）先绘制，保证被普通项正确覆盖
    for (auto& batch : m_batches) {
        if (!segmented || batch.isUnderlay || batch.displayLayer < boundaryLayer) {
            renderBatch(frameState, batch, projectionMatrix);
        }
    }
    if (segmented) {
        // 模糊面片：采样本帧新算或缓存的链纹理，不透明替换其下的清晰背景
        backdropBlur.renderBlurQuads(frameState);
        for (auto& batch : m_batches) {
            if (!batch.isUnderlay && batch.displayLayer >= boundaryLayer) {
                renderBatch(frameState, batch, projectionMatrix);
            }
        }
    }
    RENDERINGTHREAD->setScissorRect(false, 0, 0, 0, 0);
    statistics.batchDrawCallCount = frameState->drawCallCount - drawCallsBeforeBatches;

    // 帧收尾：清空本帧模糊面片提交（组件在下一渲染帧的 update 阶段重新提交）
    backdropBlur.endFrame();
    if (frameState->ssboManager) {
        frameState->ssboManager->endSubmission();
    }
}

// ---------------------------------------------------------------------------
// 单批次绘制
// ---------------------------------------------------------------------------
void BatchManager::renderBatch(const std::shared_ptr<FrameState>& frameState, RenderBatch& batch, Matrix4& projectionMatrix) {
    if (batch.materials.empty()) return;
    applyClipRect(frameState, batch.clipRect);
    drawBatch(frameState, batch, projectionMatrix);
}

void BatchManager::renderBatchToBackdrop(const std::shared_ptr<FrameState>& frameState, RenderBatch& batch, Matrix4& projectionMatrix) {
    if (batch.materials.empty()) return;
    auto& backdropBlur = BackdropBlurManager::getInstance();
    const uint32_t regionMask = backdropBlur.regionMaskForBatch(batch);
    if (regionMask == 0) {
        return; // 整批都在刷新区域之外
    }
    for (size_t region = 0; region < backdropBlur.getRefreshRegionCount(); ++region) {
        if ((regionMask & (1u << region)) == 0) {
            continue;
        }
        // scissor = 批次裁剪 ∩ 区域；交为空说明该批次在此区域内不可见
        if (!backdropBlur.applyRegionClip(batch.clipRect, region)) {
            continue;
        }
        drawBatch(frameState, batch, projectionMatrix);
    }
}

void BatchManager::drawBatch(const std::shared_ptr<FrameState>& frameState, RenderBatch& batch, Matrix4& projectionMatrix) {
    auto& statistics = *frameState->batchStatistics;
    if (frameState->isSSBOSupport && batch.isSSBOShader && batch.materials.size() > 1) {
        ++statistics.ssboBatchCount;
        renderSSBOBatch(frameState, batch);
    } else {
        ++statistics.standardBatchCount;
        if (batch.isSSBOShader && batch.materials.size() > 1 && !frameState->isSSBOSupport) {
            ++statistics.ssboFallbackBatchCount;
            renderNonSSBOFallback(frameState, batch, projectionMatrix);
        } else {
            renderStandardBatch(frameState, batch, projectionMatrix);
        }
    }
}

// ---------------------------------------------------------------------------
// 清空：归还批次池，交换可渲染列表以支持增量比对
// ---------------------------------------------------------------------------
void BatchManager::clear() {
    // 保留本帧可渲染列表用于下一帧增量比对
    m_prevRenderables.swap(m_renderables);
    m_renderables.clear();
    m_prevUnderlayRenderables.swap(m_underlayRenderables);
    m_underlayRenderables.clear();
    m_insertionCounter = 0;
}


// ===================================================================
// 内部实现
// ===================================================================

BatchCompatibilityKey BatchManager::createBatchKey(const std::shared_ptr<Material>& material, const std::shared_ptr<MeshFilter>& meshFilter) {
    BatchCompatibilityKey key;
    if (!material) return key;

    key.materialStateHash = material->getBatchCompatibilityHash();
    if (meshFilter && meshFilter->getMesh()) {
        key.meshStateHash = meshFilter->getMesh()->getBatchCompatibilityHash();
        key.instancedQuad = MaterialInternal::supportsInstancedQuad(*material) && meshFilter->isStandardCenteredQuad();
    }
    return key;
}

bool BatchManager::isRenderableListUnchanged() const {
    if (m_batchesDirty) return false;
    if (!BatchBuilder::areRenderItemListsEquivalent(m_underlayRenderables, m_prevUnderlayRenderables)) {
        return false;
    }
    return BatchBuilder::areRenderItemListsEquivalent(m_renderables, m_prevRenderables);
}

void BatchManager::buildBatches(BatchStatistics& statistics) {
    RenderBatchPool::getInstance().releaseAll(m_batches);
    // underlay（阴影等底层效果）先合批，保证绘制顺序在前
    buildFromItems(m_underlayRenderables, statistics, true);
    buildFromItems(m_renderables, statistics, false);
    m_batchesDirty = false;
}

void BatchManager::buildFromItems(const std::vector<RenderItem>& items, BatchStatistics& statistics, bool underlay) {
    if (items.empty()) return;

    const BatchBuildResult result = m_batchBuilder.build(items);
    for (const auto reason : result.breakReasons) {
        statistics.recordBreak(reason);
    }

    m_batches.reserve(m_batches.size() + result.groups.size());
    for (const auto& group : result.groups) {
        if (group.itemIndices.empty()) continue;
        const auto& firstItem = items[group.itemIndices.front()];
        RenderBatch newBatch = RenderBatchPool::getInstance().acquire(
            firstItem.material->getShaderName(),
            firstItem.material->isSSBOShader());
        newBatch.ssboLayout = firstItem.material->getSSBOLayout();
        newBatch.clipRect = firstItem.clipRect;
        // 分段归属标记：canBatch 保证组内 displayLayer 一致，取组首项即可
        newBatch.displayLayer = firstItem.displayLayer;
        newBatch.isUnderlay = underlay;
        newBatch.isInstancedQuad = firstItem.batchKey.instancedQuad;

        for (const uint32_t itemIndex : group.itemIndices) {
            const auto& item = items[itemIndex];
            newBatch.materials.emplace_back(item.material);
            newBatch.meshFilters.emplace_back(item.meshFilter);
            newBatch.transforms.emplace_back(item.transform);
        }
        m_batches.emplace_back(std::move(newBatch));
    }
}

void BatchManager::applyClipRect(const std::shared_ptr<FrameState>& frameState, const ClipRect& clipRect) {
    if (!clipRect.enabled) {
        RENDERINGTHREAD->setScissorRect(false, 0, 0, 0, 0);
        return;
    }

    const int32_t left = std::max(0, static_cast<int32_t>(std::floor(clipRect.left)));
    const int32_t top = std::max(0, static_cast<int32_t>(std::floor(clipRect.top)));
    const int32_t right = std::min(frameState->framebufferWidth, static_cast<int32_t>(std::ceil(clipRect.right)));
    const int32_t bottom = std::min(frameState->framebufferHeight, static_cast<int32_t>(std::ceil(clipRect.bottom)));
    const int32_t width = std::max(0, right - left);
    const int32_t height = std::max(0, bottom - top);
    const int32_t glY = std::max(0, frameState->framebufferHeight - bottom);
    RENDERINGTHREAD->setScissorRect(true, left, glY, width, height);
}

// ---------------------------------------------------------------------------
// SSBO 实例化渲染路径
// ---------------------------------------------------------------------------
void BatchManager::renderSSBOBatch(std::shared_ptr<FrameState> frameState, RenderBatch& batch) {
    auto ssboManager = frameState->ssboManager;
    ssboManager->bindBatch(batch);

    auto material = batch.materials[0];
    if (batch.isInstancedQuad) {
        MaterialInternal::applyBatch(*material, true);
        m_ubo->bind(MaterialInternal::instancedQuadBatchShader(*material));
        RENDERINGTHREAD->drawInstancedUnitQuad(static_cast<int32_t>(batch.materials.size()));
        ++frameState->drawCallCount;
        return;
    }
    material->applyBatch();
    batch.vertexArray->updateFromMeshes(frameState, MaterialInternal::batchShader(*material), batch.meshFilters);

    m_ubo->bind(MaterialInternal::batchShader(*material));
    batch.vertexArray->draw(frameState);
}

// ---------------------------------------------------------------------------
// 标准逐对象渲染路径
// ---------------------------------------------------------------------------
void BatchManager::renderStandardBatch(std::shared_ptr<FrameState> frameState, RenderBatch& batch, Matrix4& projectionMatrix) {
    for (size_t index = 0; index < batch.materials.size(); index++) {
        auto material = batch.materials[index];
        Matrix4 modelMatrix = batch.transforms[index]->getWorldMatrix();
        if (batch.isSSBOShader) {
            material->setMatrix4("model", modelMatrix);
            // 统一槽位 uniform（u_color0 / u_geomAttr / ...）由绑定表打包，
            // 与 SSBO 填充共用同一份声明，两条路径不会分叉。
            packSSBOLayoutUniforms(*material);
        } else {
            material->setMatrix4("mvp", projectionMatrix * modelMatrix);
        }
        material->apply();

        auto meshFilter = batch.meshFilters[index];
        auto meshRenderer = meshFilter->getComponent<MeshRenderer>();
        if (!meshRenderer) {
            continue;
        }
        meshRenderer->getVertexArray()->updateFromMeshes(frameState, MaterialInternal::shader(*material), {batch.meshFilters[index]});
        if (batch.isSSBOShader) {
            m_ubo->bind(MaterialInternal::shader(*material));
        }
        meshRenderer->getVertexArray()->draw(frameState);
    }
}

void BatchManager::renderNonSSBOFallback(std::shared_ptr<FrameState> frameState, RenderBatch& batch, Matrix4& projectionMatrix) {
    renderStandardBatch(frameState, batch, projectionMatrix);
}
} // namespace morrow
