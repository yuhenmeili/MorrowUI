#ifndef MORROW_WIDGET_H_
#define MORROW_WIDGET_H_

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "morrow/base/ComponentManager.h"
#include "morrow/scene3d/FrameState.h"
#include "MathUtils.h"
#include "Rect.h"

namespace morrow {
class Interaction;
class MeshRenderer;
struct TouchEvent;
using namespace Math;
class Widget;

class Widget : public std::enable_shared_from_this<Widget> {
public:
    Widget();

    virtual ~Widget();

    void setWidgetName(std::string widgetName);

    virtual void setVisible(bool visible);

    /// 设置显示层（clamp 到 [-10,10]）。层级跟随语义（复合控件的内部子节点
    /// 因此无需逐个同步）：
    /// 1) 挂载：addChild 到非零层父节点时，仍处于默认层 0 的子节点继承父层；
    /// 2) 传播：父层变化时，与其原层一致的子节点跟随变化；显式放在其它层
    ///    的子节点（如滚动条相对 +2）保持不变。
    virtual void setDisplayLayer(int32_t displayLayer);

    bool getVisible() const;

    /// 自身可见性（不含父链继承；继承可见性用 getVisible()）。
    bool getSelfVisible() const;

    const std::string& getUuid() const;

    const std::string& getWidgetName() const;

    /// 控件类型名（各控件构造时经 setWidgetType 写入，如 "MRButton"）。
    const std::string& getWidgetType() const;

    int32_t getDisplayLayer() const;

    std::string getIdentityInfo();

    /// 每帧由引擎/窗口调用：收集事件目标、更新本节点组件、再递归更新子节点
    virtual void update(FrameStateSharedPtr frameState);

    /// lateUpdate: 在所有 standard update 完成后调用（用于依赖其他组件已更新的逻辑）
    virtual void lateUpdate(FrameStateSharedPtr frameState);

    virtual void onFocusChanged(bool focused);

    /// 将触摸事件派发到本 Widget 的 Interaction 组件（由事件系统调用）
    void dispatchTouchEvent(TouchEvent& event);

    virtual void addChild(std::shared_ptr<Widget> widget);

    virtual bool removeChild(std::shared_ptr<Widget> widget);

    /// 递归断开子树的父子引用环并清空 children（关停协议阶段 2 专用）。
    /// 子节点经 addChild 持有父节点强引用（Widget.cpp addChild），树是一张
    /// 引用环图，仅释放根引用不会析构整棵树；关停时由引擎在此显式断环，
    /// 使子树自底向上析构、GPU 资源删除经资源域出口正常入队。
    /// 运行期慎用：会直接析构整棵子树（等价于逐个 removeChild）。
    void detachChildrenRecursive();

    void removeFromStage();

    void requestRender(std::string caller);

    /// ------------------------------------------组件系统接口-------------------------------------------------------

    template <typename T, typename... Args>
    std::shared_ptr<T> addComponent(Args&&... args) {
        static_assert(std::is_base_of<Component, T>::value, "T must derive from Component");
        auto component = m_componentManager->addComponent<T>(std::forward<Args>(args)...);
        component->setGameObject(this);
        component->onAttach();
        component->awake();
        return component;
    }

    template <typename T>
    std::shared_ptr<T> getComponent() {
        return m_componentManager->getComponent<T>();
    }

    template <typename T>
    std::shared_ptr<T> getComponent() const {
        return m_componentManager->getComponent<T>();
    }

    template <typename T>
    std::vector<std::shared_ptr<T>> getComponents() {
        return m_componentManager->getComponents<T>();
    }

    template <typename T>
    std::vector<std::shared_ptr<T>> getComponents() const {
        return m_componentManager->getComponents<T>();
    }

    template <typename T>
    void removeComponent() {
        m_componentManager->removeComponent<T>();
    }

    ComponentManager* getComponentManager() const;

    //~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~debug~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
    virtual void debug(const std::string& flag);

    virtual void debugTraversal(const std::string& flag);

    virtual void debugTexture();

public:
    std::shared_ptr<Widget> m_parent;
    std::vector<std::shared_ptr<Widget>> m_children;

protected:
    void setWidgetType(std::string widgetType);

    std::string m_widgetName;
    std::string m_widgetType = "MRWidget";
    std::atomic_bool m_visible{true};
    // 显示层级[-10,10]， 动效默认为1
    int32_t m_displayLayer = 0;
    // 组件管理系统
    std::unique_ptr<ComponentManager> m_componentManager;

private:
    /// 层级跟随传播的实现：把仍处于 previousLayer 的子节点直接改为
    /// newLayer 并递归。刻意不触发逐子节点排序（中间态排序会打乱同层
    /// 兄弟的绘制顺序），由 setDisplayLayer 在传播结束后统一排一次。
    void propagateDisplayLayer(int32_t previousLayer, int32_t newLayer);

    std::string m_uniqueID = Math::generate_uuid();
};
}  // namespace morrow

#endif /* MORROW_WIDGET_H_ */
