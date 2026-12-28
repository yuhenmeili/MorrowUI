//
// Created by 0060328 on 25-10-21.
//

#include "ssbo/ShaderStorageBuffer.h"
#include "GPUResourceDomain.h"
#include "GlobalObject.h"
#include "RenderDeviceProxy.h"

namespace morrow {
ShaderStorageBuffer::ShaderStorageBuffer() {
}

ShaderStorageBuffer::~ShaderStorageBuffer() {
    // 补齐删除出口：SSBO 归本对象独占（批次池关停 clear 时随对象释放），
    // 删除统一经资源域出口（方案 A）。
    GPUResourceDomain::current().deleteSSBO(m_ssbo);
}

void ShaderStorageBuffer::resize(size_t size) {
    if (!m_ssbo.isValid()) {
        m_ssbo = RENDERINGTHREAD->createSSBO();
    }
    auto* pool = RENDERINGTHREAD->getSSBODataRecyclePool();
    m_ssboData = pool ? pool->acquire() : std::make_shared<SSBOData>();
    m_ssboData->data.resize(size);
    m_ssboData->size = static_cast<uint32_t>(size);
}

void ShaderStorageBuffer::update() {
    RENDERINGTHREAD->updateSSBO(m_ssbo, m_ssboData, 0);
}

void ShaderStorageBuffer::bind() {
    if (m_ssbo.isValid()) {
        RENDERINGTHREAD->bindSSBO(m_ssbo, 0);
    }
}

void* ShaderStorageBuffer::getDataPtr() const {
    return m_ssboData->data.data();
}
} // morrow
