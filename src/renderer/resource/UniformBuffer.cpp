//
// Created by 0060328 on 25-10-21.
//

#include "UniformBuffer.h"
#include "morrow/scene3d/FrameState.h"
#include "GPUResourceDomain.h"
#include "GlobalObject.h"
#include "morrow/OrthographicCamera.h"
#include "RenderDeviceProxy.h"

#include <cstring>

namespace morrow {
UniformBuffer::UniformBuffer() {
}

UniformBuffer::~UniformBuffer() {
    // 补齐删除出口（原 TODO release ubo）：UBO 归本对象独占，删除统一经
    // 资源域出口（方案 A）。
    GPUResourceDomain::current().deleteUBO(m_globalUBO);
}

void UniformBuffer::update(std::shared_ptr<FrameState> frameState) {
    if (!m_globalUBO.isValid()) {
        m_globalUBO = RENDERINGTHREAD->createUBO();
    }
    auto pV = frameState->camera->getProjectionView();
    if (m_projectionView == pV) {
        // LOG_I("ProjectionView matrix is not changed, skip UBO update");
    } else {
        m_projectionView.copy(pV);

        auto* pool = RENDERINGTHREAD->getUBODataRecyclePool();
        auto globalUBOData = pool ? pool->acquire() : std::make_shared<UBOData>();
        globalUBOData->size = sizeof(Matrix4);
        globalUBOData->data.resize(sizeof(Matrix4));
        std::memcpy(globalUBOData->data.data(), pV.elements, sizeof(Matrix4));
        RENDERINGTHREAD->updateUBO(m_globalUBO, globalUBOData);
    }
}

void UniformBuffer::bind(HwGPUProgram shader) {
    RENDERINGTHREAD->bindUBO(shader, m_globalUBO, "Global", 0);
}
} // morrow
