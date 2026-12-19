// ResourceRegistry.cpp
//
// GPU 资源注册表实现

#include "ResourceRegistry.h"

#include <string>
#include "morrow/utils/Log.h"

namespace morrow {

namespace {

template <typename T>
uint32_t countLive(const std::vector<T*>& vec) {
    uint32_t count = 0;
    for (const T* obj : vec) {
        if (obj) ++count;
    }
    return count;
}

} // namespace

ResourceRegistry::~ResourceRegistry() {
    // 兜底报告（对照 Godot ~RID_Alloc："N RID allocations were leaked at exit"）：
    // 正常流程资源应在关停协议阶段 2/3 全部销毁并经关停审计（阶段 4）确认；
    // 走到这里仍有残留，说明有对象绕过了关停协议（如进程级静态持有的前端
    // 对象），逐类型打印后统一回收，不再静默。
    logAllocationStats("ResourceRegistry dtor (device teardown)");
    if (logLiveResources("ResourceRegistry dtor (device teardown)") > 0) {
        LOG_E("ResourceRegistry: leftover GPU objects are force-deleted at device teardown");
    }
    // 清理所有未销毁的资源（防御性，正常流程应在 shutdown 前全部销毁）
    for (auto* obj : m_textures)       { delete obj; }
    for (auto* obj : m_vbos)           { delete obj; }
    for (auto* obj : m_ubos)           { delete obj; }
    for (auto* obj : m_ssbos)          { delete obj; }
    for (auto* obj : m_programs)       { delete obj; }
    for (auto* obj : m_renderTargets)  { delete obj; }
}

// ─────────────────────────────────────────────────────────────────
// 前端分配（线程安全，非阻塞）
// ─────────────────────────────────────────────────────────────────

HwTexture2D ResourceRegistry::allocateTexture2D() {
    return HwTexture2D{ m_nextTextureId.fetch_add(1, std::memory_order_relaxed) };
}

HwVBO ResourceRegistry::allocateVBO() {
    return HwVBO{ m_nextVboId.fetch_add(1, std::memory_order_relaxed) };
}

HwUBO ResourceRegistry::allocateUBO() {
    return HwUBO{ m_nextUboId.fetch_add(1, std::memory_order_relaxed) };
}

HwSSBO ResourceRegistry::allocateSSBO() {
    return HwSSBO{ m_nextSsboId.fetch_add(1, std::memory_order_relaxed) };
}

HwGPUProgram ResourceRegistry::allocateGPUProgram() {
    return HwGPUProgram{ m_nextProgramId.fetch_add(1, std::memory_order_relaxed) };
}

HwRenderTarget ResourceRegistry::allocateRenderTarget() {
    return HwRenderTarget{ m_nextRenderTargetId.fetch_add(1, std::memory_order_relaxed) };
}

// ─────────────────────────────────────────────────────────────────
// 渲染线程提交
// ─────────────────────────────────────────────────────────────────

void ResourceRegistry::commitTexture2D(HwTexture2D handle, GlTexture2D* obj) {
    ensureCapacity(m_textures, handle.id);
    m_textures[handle.id] = obj;
}

void ResourceRegistry::commitVBO(HwVBO handle, GlVBO* obj) {
    ensureCapacity(m_vbos, handle.id);
    m_vbos[handle.id] = obj;
}

void ResourceRegistry::commitUBO(HwUBO handle, GlUBO* obj) {
    ensureCapacity(m_ubos, handle.id);
    m_ubos[handle.id] = obj;
}

void ResourceRegistry::commitSSBO(HwSSBO handle, GlSSBO* obj) {
    ensureCapacity(m_ssbos, handle.id);
    m_ssbos[handle.id] = obj;
}

void ResourceRegistry::commitGPUProgram(HwGPUProgram handle, GlProgram* obj) {
    ensureCapacity(m_programs, handle.id);
    m_programs[handle.id] = obj;
}

void ResourceRegistry::commitRenderTarget(HwRenderTarget handle, GlRenderTarget* obj) {
    ensureCapacity(m_renderTargets, handle.id);
    m_renderTargets[handle.id] = obj;
}

// ─────────────────────────────────────────────────────────────────
// 渲染线程销毁
// ─────────────────────────────────────────────────────────────────

void ResourceRegistry::destroyTexture2D(HwTexture2D handle) {
    if (handle.id == 0 || handle.id >= m_textures.size()) return;
    delete m_textures[handle.id];
    m_textures[handle.id] = nullptr;
}

void ResourceRegistry::destroyVBO(HwVBO handle) {
    if (handle.id == 0 || handle.id >= m_vbos.size()) return;
    delete m_vbos[handle.id];
    m_vbos[handle.id] = nullptr;
}

void ResourceRegistry::destroyUBO(HwUBO handle) {
    if (handle.id == 0 || handle.id >= m_ubos.size()) return;
    delete m_ubos[handle.id];
    m_ubos[handle.id] = nullptr;
}

void ResourceRegistry::destroySSBO(HwSSBO handle) {
    if (handle.id == 0 || handle.id >= m_ssbos.size()) return;
    delete m_ssbos[handle.id];
    m_ssbos[handle.id] = nullptr;
}

void ResourceRegistry::destroyGPUProgram(HwGPUProgram handle) {
    if (handle.id == 0 || handle.id >= m_programs.size()) return;
    delete m_programs[handle.id];
    m_programs[handle.id] = nullptr;
}

void ResourceRegistry::destroyRenderTarget(HwRenderTarget handle) {
    if (handle.id == 0 || handle.id >= m_renderTargets.size()) return;
    delete m_renderTargets[handle.id];
    m_renderTargets[handle.id] = nullptr;
}

// ─────────────────────────────────────────────────────────────────
// 渲染线程查询
// ─────────────────────────────────────────────────────────────────

GlTexture2D* ResourceRegistry::getTexture2D(HwTexture2D handle) const {
    if (handle.id == 0 || handle.id >= m_textures.size()) return nullptr;
    return m_textures[handle.id];
}

GlVBO* ResourceRegistry::getVBO(HwVBO handle) const {
    if (handle.id == 0 || handle.id >= m_vbos.size()) return nullptr;
    return m_vbos[handle.id];
}

GlUBO* ResourceRegistry::getUBO(HwUBO handle) const {
    if (handle.id == 0 || handle.id >= m_ubos.size()) return nullptr;
    return m_ubos[handle.id];
}

GlSSBO* ResourceRegistry::getSSBO(HwSSBO handle) const {
    if (handle.id == 0 || handle.id >= m_ssbos.size()) return nullptr;
    return m_ssbos[handle.id];
}

GlProgram* ResourceRegistry::getGPUProgram(HwGPUProgram handle) const {
    if (handle.id == 0 || handle.id >= m_programs.size()) return nullptr;
    return m_programs[handle.id];
}

GlRenderTarget* ResourceRegistry::getRenderTarget(HwRenderTarget handle) const {
    if (handle.id == 0 || handle.id >= m_renderTargets.size()) return nullptr;
    return m_renderTargets[handle.id];
}

// ─────────────────────────────────────────────────────────────────
// 关停审计
// ─────────────────────────────────────────────────────────────────

uint32_t ResourceRegistry::liveTexture2DCount() const { return countLive(m_textures); }

uint32_t ResourceRegistry::liveVBOCount() const { return countLive(m_vbos); }

uint32_t ResourceRegistry::liveUBOCount() const { return countLive(m_ubos); }

uint32_t ResourceRegistry::liveSSBOCount() const { return countLive(m_ssbos); }

uint32_t ResourceRegistry::liveGPUProgramCount() const { return countLive(m_programs); }

uint32_t ResourceRegistry::liveRenderTargetCount() const { return countLive(m_renderTargets); }

uint32_t ResourceRegistry::logLiveResources(const char* context) const {
    struct Entry {
        const char* type;
        uint32_t count;
        const std::vector<uint32_t> ids;
    };
    auto liveIds = [](const auto& vec, uint32_t count) {
        std::vector<uint32_t> ids;
        ids.reserve(count);
        uint32_t i = 0;
        for (const auto* obj : vec) {
            if (obj) ids.push_back(i);
            ++i;
        }
        return ids;
    };
    const Entry entries[] = {
        {"texture2D",     liveTexture2DCount(),    liveIds(m_textures, liveTexture2DCount())},
        {"vbo",           liveVBOCount(),          liveIds(m_vbos, liveVBOCount())},
        {"ubo",           liveUBOCount(),          liveIds(m_ubos, liveUBOCount())},
        {"ssbo",          liveSSBOCount(),         liveIds(m_ssbos, liveSSBOCount())},
        {"gpuProgram",    liveGPUProgramCount(),   liveIds(m_programs, liveGPUProgramCount())},
        {"renderTarget",  liveRenderTargetCount(), liveIds(m_renderTargets, liveRenderTargetCount())},
    };
    uint32_t total = 0;
    for (const auto& entry : entries) {
        if (entry.count > 0) {
            std::string idList;
            const size_t maxList = 8;
            for (size_t i = 0; i < entry.ids.size() && i < maxList; ++i) {
                idList += (i ? "," : "") + std::to_string(entry.ids[i]);
            }
            if (entry.ids.size() > maxList) idList += ",...";
            LOG_E("{}: {} live {} object(s) not deleted at engine shutdown [id {}]",
                  context, entry.count, entry.type, idList);
        }
        total += entry.count;
    }
    return total;
}

void ResourceRegistry::logAllocationStats(const char* context) const {
    if (m_allocationStatsLogged) {
        return;
    }
    m_allocationStatsLogged = true;
    LOG_I("{}: handle growth (allocated/table): texture2D {}/{}, vbo {}/{}, ubo {}/{}, "
          "ssbo {}/{}, gpuProgram {}/{}, renderTarget {}/{}",
          context,
          m_nextTextureId.load(std::memory_order_relaxed) - 1, m_textures.size(),
          m_nextVboId.load(std::memory_order_relaxed) - 1, m_vbos.size(),
          m_nextUboId.load(std::memory_order_relaxed) - 1, m_ubos.size(),
          m_nextSsboId.load(std::memory_order_relaxed) - 1, m_ssbos.size(),
          m_nextProgramId.load(std::memory_order_relaxed) - 1, m_programs.size(),
          m_nextRenderTargetId.load(std::memory_order_relaxed) - 1, m_renderTargets.size());
}

} // namespace morrow
