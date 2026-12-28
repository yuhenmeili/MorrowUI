#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "SSBOLayoutComponent.h"

namespace morrow {

class Material;
class SSBOData;
struct RenderBatch;

class SSBOManager {
public:
    const SSBOLayout* getLayout(const SSBOLayoutComponent& component) const {
        return &component.getLayout();
    }

    /// 一次 BatchManager::renderBatches 提交开始：推进提交纪元、重置 arena 游标。
    void beginSubmission();

    /// 为 SSBO 批在共享实例 arena 中分配区间并把实例数据填入 CPU staging。
    /// 返回 false 表示该批数据无效（已记录 LOG_E，保持既有安全退化行为）。
    bool appendBatch(RenderBatch& batch);

    /// 把本次提交的整块 staging 写入设备实例 arena（一次上传命令）。
    void submitArena();

    /// 每次 SSBO 批绘制前调用：绑定该批在 arena 当前分段内的区间。
    void bindBatch(const RenderBatch& batch);

    /// 结束一次提交：为当前 arena 分段插入 fence 并推进到下一分段。
    void endSubmission();

    /// 关停阶段 2：释放 CPU staging 并输出 arena 使用汇总。
    void releaseResources();

private:
    // ── 参数绑定护栏（ARCHITECTURE.md 不变量 22）──
    // 合并 SSBO 批只消费绑定表字段与纹理；材质中未登记的参数会被静默丢弃。
    // 逐帧检测合并批内各材质的参数名与绑定表的差集，违规按 (layout, 参数)
    // 限流输出一次 LOG_W。仅主线程（commitRenderPass）访问。
    void validateBatchParamBindings(const std::string& shaderName, const SSBOLayout& layout, const RenderBatch& batch);

    uint32_t resolveAlignment() const;

    struct ValidatedMaterial {
        std::weak_ptr<Material> material;
        std::string layoutName;
        uint64_t paramNameRevision = 0;
    };

    // 上传纪元：一次 renderBatches 提交内批次复用已上传数据（只重绑区间）
    uint64_t m_uploadEpoch = 0;
    // 本次提交在 arena 分段内的字节游标与偏移对齐
    uint32_t m_cursor = 0;
    uint32_t m_alignment = 256;
    bool m_hasData = false;
    bool m_submitted = false;
    // 本次提交的 CPU staging（整块提交数据，上传一次）
    std::shared_ptr<SSBOData> m_staging;

    // 诊断（不变量 13/20）：关停时汇总输出
    uint64_t m_submissionCount = 0;
    uint64_t m_batchCount = 0;
    size_t m_maxFrameBytes = 0;
    bool m_deviceResourcesReleased = false;

    std::unordered_map<const SSBOLayout*, std::unordered_set<std::string>> m_consumedPropertiesCache;
    // 参数名集合未变、layout 未变的材质只需校验一次（见 validateBatchParamBindings）
    std::unordered_map<const Material*, ValidatedMaterial> m_validatedMaterials;
    std::vector<std::string> m_paramNamesScratch;
    std::unordered_set<std::string> m_warnedParamKeys;
    uint64_t m_droppedParamHits = 0;
};

}  // namespace morrow
