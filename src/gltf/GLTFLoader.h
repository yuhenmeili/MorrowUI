//
// Created by lance on 2026/3/31.
//

#ifndef MORROW_GUI_GLTFLOADER_H
#define MORROW_GUI_GLTFLOADER_H

#include <string>
#include <memory>
#include "morrow/GLTFTypes.h"

namespace morrow {

/**
 * GLTFLoader – two-phase loader:
 *
 *  Phase A (background thread): tinygltf parse → GLTFScene (pure CPU data).
 *         VBOData are packed here; texture pixel bytes are kept alive via
 *         ordinary CPU texture data copied by RenderDeviceProxy in threaded mode.
 *
 *  Phase B (main/callback thread): caller hands the GLTFScene to
 *         GLTFSceneBuilder which uploads GPU resources via the proxy.
 *
 * Usage:
 *   GLTFLoader::loadAsync("model.glb", [](auto scene, auto err){ ... });
 *   GLTFLoader::loadSync ("model.glb")  → returns GLTFScene or nullptr
 */
class GLTFLoader {
public:
    /**
     * Asynchronous load. The callback runs on an internal bounded worker pool
     * (default 2 threads); parse/callback exceptions are contained there.
     * only CPU-side parsing should happen there. Forward scene/UI/GPU work to
     * the main thread before touching engine objects.
     */
    static void loadAsync(const std::string& path, GLTFLoadCallback callback);

    /**
     * Synchronous load (blocks caller thread).  Returns nullptr on failure
     * and fills outError.
     */
    static std::shared_ptr<GLTFScene> loadSync(const std::string& path,
                                               std::string&        outError);

    /**
     * 等待全部在途异步解析线程结束并回收（关停协议阶段 2 调用）。
     * 解析线程此前 detach：进程退出时可能仍在解析并访问已析构的静态对象
     *（评估文档 4.4-4）。引擎关停时必须先汇合，使解析线程的生命周期
     * 覆盖在 Engine 存活期内。
     */
    static void joinPending();
};

} // namespace morrow

#endif //MORROW_GUI_GLTFLOADER_H
