//
// Created by 0060328 on 25-10-23.
//

#include "SSBOManager.h"

#include <cstdint>

#include "morrow/Material.h"
#include "morrow/utils/Log.h"
#include "MaterialInternal.h"
#include "ssbo/SSBOFieldBinding.h"

namespace morrow {

void SSBOManager::beginUploadEpoch() {
    ++m_uploadEpoch;
}

void SSBOManager::updateSSBO(RenderBatch& batch) {
    if (!batch.ssboLayout) {
        LOG_E("No SSBO layout selected for shader '{}', skip SSBO update", batch.shaderName);
        return;
    }
    // 同帧重复绘制（如 backdrop 区域循环后再次画屏幕）：数据已在当前纪元上传，
    // 只把绑定区间重新指向对应 SSBO（绑定点是全局状态，不能省）。
    if (batch.ssbo && batch.ssboUploadEpoch == m_uploadEpoch) {
        batch.ssbo->bind();
        return;
    }
    if (updateSSBOForShader(batch.shaderName, batch)) {
        batch.ssboUploadEpoch = m_uploadEpoch;
    }
}

bool SSBOManager::updateSSBOForShader(const std::string& shaderName, RenderBatch& batch) {
    if (batch.ssbo == nullptr) {
        LOG_E("{} batch SSBO is null", shaderName);
        return false;
    }

    const SSBOLayout* layout = getLayout(*batch.ssboLayout);
    if (!layout->isValid()) {
        LOG_E("Invalid SSBO layout for shader '{}': elementSize={}, fields={}, filler={}", shaderName, layout->elementSize, layout->fields.size(),
              static_cast<bool>(layout->filler));
        return false;
    }

    const auto batchSize = batch.materials.size();
    if (batch.transforms.size() != batchSize || batch.meshFilters.size() != batchSize) {
        LOG_E("Batch array length mismatch for shader '{}': materials={}, transforms={}, meshFilters={}", shaderName, batchSize, batch.transforms.size(), batch.meshFilters.size());
        return false;
    }

    validateBatchParamBindings(shaderName, *layout, batch);

    batch.ssbo->resize(batchSize * layout->elementSize);
    auto ptr = static_cast<uint8_t*>(batch.ssbo->getDataPtr());
    for (size_t i = 0; i < batchSize; i++) {
        void* instanceData = ptr + i * layout->elementSize;
        fillSSBOInstance(*layout, instanceData, batch, i);
    }
    batch.ssbo->update();
    return true;
}

void SSBOManager::validateBatchParamBindings(const std::string& shaderName, const SSBOLayout& layout, const RenderBatch& batch) {
    if (batch.materials.size() <= 1 || layout.fields.empty()) {
        return;
    }

    auto cached = m_consumedPropertiesCache.find(&layout);
    if (cached == m_consumedPropertiesCache.end()) {
        cached = m_consumedPropertiesCache.emplace(&layout, std::unordered_set<std::string>()).first;
        collectLayoutConsumedProperties(layout, cached->second);
    }
    const std::unordered_set<std::string>& consumed = cached->second;

    // 受限回收：已销毁材质的校验记录在超过阈值时清理，避免长期驻留。
    if (m_validatedMaterials.size() > 512) {
        for (auto it = m_validatedMaterials.begin(); it != m_validatedMaterials.end();) {
            if (it->second.material.expired()) {
                it = m_validatedMaterials.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (const auto& material : batch.materials) {
        if (!material) {
            continue;
        }
        // 护栏只需要在“该材质已登记的参数名集合变化”或“按不同 layout 校验”时
        // 重新扫描。参数值变化（颜色/进度等常态动画）不改变参数名集合，不应
        // 每帧重复构造字符串；材质对象以 weak_ptr 核实身份，防堆地址复用。
        const uint64_t paramNameRevision = MaterialInternal::paramNameRevision(*material);
        auto validated = m_validatedMaterials.find(material.get());
        if (validated != m_validatedMaterials.end() &&
            validated->second.material.lock().get() == material.get() &&
            validated->second.layoutName == layout.name &&
            validated->second.paramNameRevision == paramNameRevision) {
            continue;
        }
        auto& record = m_validatedMaterials[material.get()];
        record.material = material;
        record.layoutName = layout.name;
        record.paramNameRevision = paramNameRevision;

        m_paramNamesScratch.clear();
        material->collectParamNames(m_paramNamesScratch);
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
                      shaderName, batch.materials.size(), name, layout.name);
            }
        }
    }
}

}  // namespace morrow
