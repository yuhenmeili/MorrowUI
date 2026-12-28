//
// Created by 0060328 on 26-6-8.
//

#include "RenderBatchPool.h"
#include "VertexArray.h"

namespace morrow {

std::string RenderBatchPool::makeKey(const std::string& shaderName, bool isSSBOShader) {
    return shaderName + "|" + (isSSBOShader ? "1" : "0");
}

RenderBatch RenderBatchPool::acquire(const std::string& shaderName, bool isSSBOShader) {
    std::string key = makeKey(shaderName, isSSBOShader);
    auto it = m_pool.find(key);
    if (it != m_pool.end() && !it->second.empty()) {
        // 池中命中：vertexArray 已在首次创建时初始化，直接复用
        RenderBatch batch = std::move(it->second.back());
        it->second.pop_back();
        return batch;
    }
    // 池中无缓存：新建并完整初始化所有可复用资源
    RenderBatch batch;
    batch.shaderName = shaderName;
    batch.isSSBOShader = isSSBOShader;
    batch.vertexArray = std::make_shared<VertexArray>();
    return batch;
}

void RenderBatchPool::release(RenderBatch&& batch) {
    if (batch.materials.empty() && batch.meshFilters.empty() && batch.transforms.empty()) {
        return; // 空批次直接丢弃，不缓存
    }
    // 归还前清空动态数据，保留 vertexArray 等可复用资源
    batch.materials.clear();
    batch.meshFilters.clear();
    batch.transforms.clear();
    batch.ssboLayout.reset();
    batch.clipRect = {};
    batch.ssboUploadEpoch = 0;
    batch.ssboArenaOffset = 0;
    batch.ssboArenaSize = 0;
    batch.isInstancedQuad = false;

    std::string key = makeKey(batch.shaderName, batch.isSSBOShader);
    m_pool[key].emplace_back(std::move(batch));
}

void RenderBatchPool::releaseAll(std::vector<RenderBatch>& batches) {
    for (auto& batch : batches) {
        // 归还前清空动态数据
        batch.materials.clear();
        batch.meshFilters.clear();
        batch.transforms.clear();
        batch.ssboLayout.reset();
        batch.clipRect = {};
        batch.ssboUploadEpoch = 0;
        batch.ssboArenaOffset = 0;
        batch.ssboArenaSize = 0;
        batch.isInstancedQuad = false;
        // 不作废 VertexArray 的网格缓存：缓存按 Mesh 唯一 ID + 内容修订号判定，
        // 池槽位轮换到不同网格组合时 needsMeshUpload 自动识别并重传；组合等价的
        // 批次（显示/隐藏只改变分组时大量存在）可继续跳过 VBO 重建。

        std::string key = makeKey(batch.shaderName, batch.isSSBOShader);
        m_pool[key].emplace_back(std::move(batch));
    }
    batches.clear();
}

void RenderBatchPool::clear() {
    m_pool.clear();
}

} // namespace morrow
