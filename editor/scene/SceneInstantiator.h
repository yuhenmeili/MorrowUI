#ifndef MORROW_EDITOR_SCENE_INSTANTIATOR_H
#define MORROW_EDITOR_SCENE_INSTANTIATOR_H

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace morrow {
class Widget;

namespace editor {
class SceneDocument;
class ThemeAsset;
class AssetDatabase;
struct SceneNodeRecord;

using SceneInstanceMap = std::unordered_map<std::string, std::shared_ptr<Widget>>;

class SceneInstantiator {
public:
    /// instanceChain：当前场景实例化链（规范路径），用于阻止 A→B→A 递归实例化。
    /// theme：项目默认主题，节点未显式设置的属性先取主题默认值再应用。
    static bool instantiate(const SceneDocument& document, const std::shared_ptr<Widget>& stage, const AssetDatabase* assets, std::string& error,
                            SceneInstanceMap* instancesOut = nullptr, const std::vector<std::filesystem::path>* instanceChain = nullptr,
                            const ThemeAsset* theme = nullptr);

    static bool updateNode(const SceneDocument& document, const SceneNodeRecord& record, const std::shared_ptr<Widget>& instance, const AssetDatabase* assets, std::string& error);

    /// 实时同步单个属性（编辑器改一处同步一处）：只把刚改动的 key 应用到已实例化的
    /// Widget——变换键走 updateNodeTransform，锚点三键组合应用，其余单键分发；节点
    /// 改名传 "name"。不像 updateNode 那样整节点重应用（会让未改动的纹理等资源被
    /// 销毁重建）。
    static bool updateNodeProperty(const SceneDocument& document, const SceneNodeRecord& record, const std::shared_ptr<Widget>& instance, const std::string& key,
                                   const AssetDatabase* assets, std::string& error);

    static bool updateNodeTransform(const SceneNodeRecord& record, const std::shared_ptr<Widget>& instance, std::string& error);

    /// 运行时单属性直写（动画采样预览用）：不经文档，直接应用到已实例化的 Widget。
    static bool applyRuntimeProperty(const std::string& nodeType, const std::shared_ptr<Widget>& instance, const std::string& key, const std::string& value,
                                     const AssetDatabase* assets, std::string& error);
};
} // namespace editor
} // namespace morrow

#endif  // MORROW_EDITOR_SCENE_INSTANTIATOR_H