//
// Created by 0060328 on 25-10-23.
//

#include "SSBOManager.h"

#include <algorithm>
#include <cstdint>
#include <limits>

#include "BatchDataDefine.h"
#include "GlobalObject.h"
#include "GpuTypes.h"
#include "MaterialInternal.h"
#include "RenderDeviceProxy.h"
#include "morrow/Material.h"
#include "morrow/utils/Log.h"
#include "ssbo/SSBOFieldBinding.h"
#include "ssbo/SSBOMaterialPlan.h"

namespace morrow {

namespace {
RenderDeviceProxy* currentRenderDevice() {
    const auto renderingThread = GlobalObject::getInstance().getRenderingThread();
    return renderingThread ? renderingThread->getDevice().get() : nullptr;
}
}  // namespace

uint32_t SSBOManager::resolveAlignment() const {
    const auto* device = currentRenderDevice();
    uint32_t alignment = device ? device->getSSBOOffsetAlignment() : 0;
    if (alignment == 0) {
        alignment = 256;
    }
    return alignment;
}

void SSBOManager::beginSubmission() {
    ++m_uploadEpoch;
    m_cursor = 0;
    m_alignment = resolveAlignment();
    m_hasData = false;
    m_submitted = false;
    m_staging.reset();
}

bool SSBOManager::appendBatch(RenderBatch& batch) {
    if (!batch.ssboLayout) {
        LOG_E("No SSBO layout selected for shader '{}', skip SSBO batch", batch.shaderName);
        return false;
    }

    const SSBOLayout* layout = getLayout(*batch.ssboLayout);
    if (!layout->isValid()) {
        LOG_E("Invalid SSBO layout for shader '{}': elementSize={}, fields={}, filler={}", batch.shaderName, layout->elementSize, layout->fields.size(),
              static_cast<bool>(layout->filler));
        return false;
    }

    const auto batchSize = batch.materials.size();
    if (batch.transforms.size() != batchSize || batch.meshFilters.size() != batchSize) {
        LOG_E("Batch array length mismatch for shader '{}': materials={}, transforms={}, meshFilters={}", batch.shaderName, batchSize, batch.transforms.size(), batch.meshFilters.size());
        return false;
    }

    const size_t elementSize = layout->elementSize;
    if (elementSize == 0 || batchSize > static_cast<size_t>(std::numeric_limits<uint32_t>::max()) / elementSize) {
        LOG_E("SSBO arena batch too large for shader '{}': instances={}, elementSize={}", batch.shaderName, batchSize, elementSize);
        return false;
    }
    const uint32_t instanceBytes = static_cast<uint32_t>(batchSize * elementSize);
    const uint32_t alignment = m_alignment == 0 ? 256 : m_alignment;
    const uint64_t alignedOffset = ((static_cast<uint64_t>(m_cursor) + alignment - 1) / alignment) * alignment;
    const uint64_t endOffset = alignedOffset + instanceBytes;
    if (endOffset > std::numeric_limits<uint32_t>::max()) {
        LOG_E("SSBO arena overflow for shader '{}': cursor={}, bytes={}", batch.shaderName, m_cursor, instanceBytes);
        return false;
    }

    auto* device = currentRenderDevice();
    if (!device) {
        LOG_E("SSBO arena unavailable: no render device for shader '{}'", batch.shaderName);
        return false;
    }
    if (!m_staging) {
        auto* pool = device->getSSBODataRecyclePool();
        m_staging = pool ? pool->acquire() : std::make_shared<SSBOData>();
    }

    // R-1：每个材质按 (layout, 参数名集合修订) 缓存解析计划，重建时才做
    // 名字→节点指针解析与参数绑定护栏；填充阶段直接读稳定节点指针。
    const bool validateParams = batchSize > 1 && !layout->fields.empty();
    m_planScratch.clear();
    m_planScratch.reserve(batchSize);
    for (const auto& material : batch.materials) {
        if (!material) {
            LOG_E("SSBO batch '{}' contains null material", batch.shaderName);
            return false;
        }
        const uint64_t paramNameRevision = MaterialInternal::paramNameRevision(*material);
        const SSBOMaterialPlan* plan = MaterialInternal::ssboPlan(*material);
        if (!plan || plan->layoutName != layout->name || plan->paramNameRevision != paramNameRevision) {
            auto newPlan = resolveSSBOMaterialPlan(*material, *layout);
            MaterialInternal::setSSBOPlan(*material, newPlan);
            plan = newPlan.get();
            if (validateParams) {
                validateMaterialParamBindings(batch.shaderName, *layout, *material, batchSize);
            }
        }
        m_planScratch.push_back(plan);
    }

    const uint32_t offset = static_cast<uint32_t>(alignedOffset);
    const uint32_t required = static_cast<uint32_t>(endOffset);
    // 只扩不缩：池化 SSBOData 可能保留更大容量，避免逐批 resize 反复收缩/补零。
    if (m_staging->data.size() < required) {
        m_staging->data.resize(required);
    }
    auto* base = static_cast<uint8_t*>(m_staging->data.data());
    for (size_t i = 0; i < batchSize; ++i) {
        fillSSBOInstanceResolved(*layout, *m_planScratch[i], base + offset + i * elementSize, batch, i);
    }

    m_cursor = required;
    batch.ssboUploadEpoch = m_uploadEpoch;
    batch.ssboArenaOffset = offset;
    batch.ssboArenaSize = instanceBytes;
    m_hasData = true;
    ++m_batchCount;
    return true;
}

void SSBOManager::submitArena() {
    if (!m_hasData || !m_staging) {
        return;
    }
    auto* device = currentRenderDevice();
    if (!device) {
        return;
    }
    m_staging->size = m_cursor;
    m_maxFrameBytes = std::max<size_t>(m_maxFrameBytes, m_cursor);
    device->updateSSBOArena(m_staging);
    m_staging.reset();
    m_submitted = true;
    ++m_submissionCount;
}

void SSBOManager::bindBatch(const RenderBatch& batch) {
    if (!m_submitted || batch.ssboUploadEpoch != m_uploadEpoch || batch.ssboArenaSize == 0) {
        return;
    }
    if (auto* device = currentRenderDevice()) {
        device->bindSSBOArenaRange(0, batch.ssboArenaOffset, batch.ssboArenaSize);
    }
}

void SSBOManager::endSubmission() {
    if (m_submitted) {
        if (auto* device = currentRenderDevice()) {
            device->endSSBOArenaSubmission();
        }
    }
    m_hasData = false;
    m_submitted = false;
    m_cursor = 0;
    m_staging.reset();
}

void SSBOManager::releaseResources() {
    m_staging.reset();
    m_hasData = false;
    m_submitted = false;
    m_cursor = 0;
    if (!m_deviceResourcesReleased) {
        m_deviceResourcesReleased = true;
        if (auto* device = currentRenderDevice()) {
            device->releaseSSBOArena();
        }
    }
    if (m_submissionCount > 0 || m_batchCount > 0) {
        LOG_I("SSBO arena summary: maxFrameBytes={} batches={} submissions={} alignment={}", m_maxFrameBytes, m_batchCount, m_submissionCount, m_alignment);
        m_maxFrameBytes = 0;
        m_batchCount = 0;
        m_submissionCount = 0;
    }
}

void SSBOManager::validateMaterialParamBindings(const std::string& shaderName, const SSBOLayout& layout,
                                                const Material& material, size_t batchInstances) {
    auto cached = m_consumedPropertiesCache.find(layout.name);
    if (cached == m_consumedPropertiesCache.end()) {
        cached = m_consumedPropertiesCache.emplace(layout.name, std::unordered_set<std::string>()).first;
        collectLayoutConsumedProperties(layout, cached->second);
    }
    const std::unordered_set<std::string>& consumed = cached->second;

    // 护栏只需要在“该材质已登记的参数名集合变化”或“按不同 layout 校验”时
    // 重新扫描（调用方在解析计划重建时进入；值变化不改变参数名集合）。
    m_paramNamesScratch.clear();
    material.collectParamNames(m_paramNamesScratch);
    for (const auto& name : m_paramNamesScratch) {
        if (consumed.find(name) != consumed.end()) {
            continue;
        }
        ++m_droppedParamHits;
        std::string key = layout.name;
        key += '|';
        key += name;
        if (m_warnedParamKeys.insert(std::move(key)).second) {
            LOG_W("SSBO batch '{}' ({} instances): material param '{}' is not bound by layout '{}' "
                  "and is silently dropped in the merged SSBO path; route it through an SSBO slot "
                  "(ARCHITECTURE.md invariant 22)",
                  shaderName, batchInstances, name, layout.name);
        }
    }
}

}  // namespace morrow
