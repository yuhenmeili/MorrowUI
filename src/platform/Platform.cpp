//
// Created by 0060328 on 25-9-18.
//

#include "Platform.h"

#include <chrono>
#include <thread>

#include "FontManager.h"
#include "GlobalObject.h"
#include "RenderDeviceProxy.h"
#include "PlatformWindow.h"
#include "morrow/OrthographicCamera.h"
#include "morrow/base/Interaction.h"
#include "morrow/base/TouchEvent.h"
#include "morrow/base/UIWidget.h"
#include "morrow/base/Widget.h"

namespace morrow {
void Platform::initialize(bool multithread, const RenderDeviceOptions& deviceOptions) {
    m_ssboSupportPreset = deviceOptions.ssboSupportPreset;
    GlobalObject::getInstance().getRenderingThread()->run(shared_from_this(), multithread, deviceOptions);
}

PlatformWindowSharedPtr Platform::getWindow() const {
    return m_window;
}

const std::vector<PlatformWindowSharedPtr>& Platform::getWindows() const {
    return m_windows;
}

void Platform::setWindows(std::vector<PlatformWindowSharedPtr> windows) {
    if (windows.empty()) {
        return;
    }
    m_windows = std::move(windows);
    m_window = m_windows.front();
}

void Platform::setWindow(PlatformWindowSharedPtr window) {
    if (!window) {
        return;
    }
    m_window = std::move(window);
    m_windows = {m_window};
}

void Platform::waitForEvents(double timeoutSeconds) {
    if (timeoutSeconds <= 0.0)
        return;
    std::this_thread::sleep_for(std::chrono::duration<double>(timeoutSeconds));
}

void Platform::wakeEventLoop() {
}

bool Platform::shouldClose() const {
    return m_window->isWindowShouldClose();
}

std::shared_ptr<Widget> Platform::findTopmostInteractiveWidget(const std::shared_ptr<Widget>& root, float x, float y) {
    return findTopmostInteractiveWidget(root, x, y, {});
}

std::shared_ptr<Widget> Platform::findTopmostInteractiveWidget(
    const std::shared_ptr<Widget>& root,
    float x,
    float y,
    const ClipRect& inheritedClip) {
    if (!root || !root->getVisible()) {
        return nullptr;
    }
    if (!inheritedClip.contains(x, y)) {
        return nullptr;
    }

    ClipRect childClip = inheritedClip;
    if (const auto uiWidget = std::dynamic_pointer_cast<UIWidget>(root);
        uiWidget && uiWidget->getClipChildren()) {
        const Math::Rect bounds = uiWidget->getWorldSpaceAABB();
        childClip = inheritedClip.intersected(
            ClipRect::fromBounds(
                bounds.Min.x, bounds.Min.y, bounds.Max.x, bounds.Max.y));
    }

    for (auto childIt = root->m_children.rbegin(); childIt != root->m_children.rend(); ++childIt) {
        if (auto hit = findTopmostInteractiveWidget(*childIt, x, y, childClip)) {
            return hit;
        }
    }

    auto interaction = root->getComponent<Interaction>();
    if (interaction && interaction->isInteractionEnabled() && interaction->containsPoint(x, y)) {
        return root;
    }

    return nullptr;
}

void Platform::resolveInputTargets(const FrameStateSharedPtr& frameState) {
    if (!frameState || !frameState->inputEventsManager || !frameState->camera) {
        return;
    }

    auto& inputEvents = frameState->inputEventsManager->getInputEvents();
    std::vector<TouchEvent> resolvedEvents;
    resolvedEvents.reserve(inputEvents.size() * 3);

    for (auto& touchEvent : inputEvents) {
        // 事件来源窗口：多屏场景触摸可能落在任一窗口上（QNX 按事件的
        // SCREEN_PROPERTY_WINDOW 归属），命中测试必须用来源窗口自己的
        // Scene2D 树和相机参数——共享相机在各窗口渲染 pass 中被反复改写，
        // 事件阶段必须按来源窗口重配后再换算坐标
        PlatformWindowSharedPtr sourceWindow = m_window;
        if (touchEvent.windowIndex >= 0
            && touchEvent.windowIndex < static_cast<int32_t>(m_windows.size())) {
            sourceWindow = m_windows[static_cast<size_t>(touchEvent.windowIndex)];
        }
        if (sourceWindow) {
            const Vector2 srcPos = sourceWindow->getWindowPosition();
            const Vector2 srcSize = sourceWindow->getWindowSize();
            if (srcSize.x > 0.0f && srcSize.y > 0.0f) {
                frameState->camera->update(srcPos.x, srcPos.y, srcSize.x, srcSize.y);
            }
        }

        // 按压捕获复合键：(windowIndex, touchID)，两屏的 touchID 各自从 0
        // 编号，裸 ID 会跨屏冲突
        const int64_t captureKey =
            (static_cast<int64_t>(touchEvent.windowIndex) << 32)
            | (static_cast<uint32_t>(touchEvent.touchID));

        // 统一坐标：派发给控件层的事件一律为世界系（中心原点、Y 向上），
        // 与控件 AABB / Interaction 命中矩形同系，处理器无需再做转换。
        const auto worldPoint = frameState->camera->screenToWorld(touchEvent.positionX, touchEvent.positionY);
        touchEvent.positionX = worldPoint.x;
        touchEvent.positionY = worldPoint.y;

        touchEvent.target.reset();
        std::shared_ptr<Widget> resolvedTarget;
        bool fromCapture = false;
        const bool isKeyboardEvent = touchEvent.eventType == TOUCH_EVENT_TYPE_CHARACTER || touchEvent.eventType == TOUCH_EVENT_TYPE_KEY_DOWN;
        if (isKeyboardEvent) {
            resolvedTarget = m_keyboardFocusTarget.lock();
            // 焦点控件已随弹层等隐藏时不再接收按键（否则文字输入落进不可见的输入框），
            // 并清掉悬挂焦点，待下一次点击重新指派
            if (resolvedTarget && !resolvedTarget->getVisible()) {
                m_keyboardFocusTarget.reset();
                resolvedTarget = nullptr;
            }
        }
        const bool isCapturedEvent = touchEvent.eventType == TOUCH_EVENT_TYPE_MOVE || touchEvent.eventType == TOUCH_EVENT_TYPE_RELEASE;
        if (!isKeyboardEvent && isCapturedEvent) {
            auto captureIt = m_pointerCaptureTargets.find(captureKey);
            if (captureIt != m_pointerCaptureTargets.end()) {
                resolvedTarget = captureIt->second.lock();
                fromCapture = (resolvedTarget != nullptr);
                if (!resolvedTarget) {
                    m_pointerCaptureTargets.erase(captureIt);
                }
            }
        }
        if (!isKeyboardEvent && !resolvedTarget) {
            resolvedTarget = findTopmostInteractiveWidget(sourceWindow->scene2D(), touchEvent.positionX, touchEvent.positionY);
        }
        touchEvent.target = resolvedTarget;

        if (touchEvent.deviceType == TOUCH_DEVICE_TYPE_MOUSE &&
            (touchEvent.eventType == TOUCH_EVENT_TYPE_MOVE || touchEvent.eventType == TOUCH_EVENT_TYPE_WHEEL)) {
            // Capture controls the MOVE target while dragging, whereas hover
            // transitions follow the widget physically under the cursor. 未捕获时
            // 二者在同一坐标下命中结果一致，直接复用 resolvedTarget，省一次全树遍历。
            // 滚轮也要刷新 hover：指针不动但内容已从指针下滚走，否则按钮
            // hover 状态卡在滚走的控件上。
            std::shared_ptr<Widget> hoverTarget = fromCapture ? findTopmostInteractiveWidget(sourceWindow->scene2D(), touchEvent.positionX, touchEvent.positionY) : resolvedTarget;
            auto previousHover = m_hoverTarget.lock();
            if (previousHover != hoverTarget) {
                if (previousHover) {
                    TouchEvent leaveEvent = touchEvent;
                    leaveEvent.eventType = TOUCH_EVENT_TYPE_POINTER_LEAVE;
                    leaveEvent.target = previousHover;
                    resolvedEvents.push_back(std::move(leaveEvent));
                }
                if (hoverTarget) {
                    TouchEvent enterEvent = touchEvent;
                    enterEvent.eventType = TOUCH_EVENT_TYPE_POINTER_ENTER;
                    enterEvent.target = hoverTarget;
                    resolvedEvents.push_back(std::move(enterEvent));
                }
            }
            m_hoverTarget = hoverTarget;
        }

        if (touchEvent.eventType == TOUCH_EVENT_TYPE_TOUCH) {
            auto previousFocus = m_keyboardFocusTarget.lock();
            std::shared_ptr<Widget> nextFocus;
            if (resolvedTarget) {
                auto interaction = resolvedTarget->getComponent<Interaction>();
                if (interaction && interaction->isKeyboardFocusable()) {
                    nextFocus = resolvedTarget;
                }
            }
            if (previousFocus != nextFocus) {
                if (previousFocus)
                    previousFocus->onFocusChanged(false);
                if (nextFocus)
                    nextFocus->onFocusChanged(true);
                m_keyboardFocusTarget = nextFocus;
            }
            if (resolvedTarget) {
                m_pointerCaptureTargets[captureKey] = resolvedTarget;
            } else {
                m_pointerCaptureTargets.erase(captureKey);
            }
        } else if (touchEvent.eventType == TOUCH_EVENT_TYPE_RELEASE) {
            m_pointerCaptureTargets.erase(captureKey);
        }

        resolvedEvents.push_back(std::move(touchEvent));
    }

    inputEvents = std::move(resolvedEvents);
    frameState->inputEventsManager->notifyInputEventsResolved();
}

void Platform::ensureRenderCapabilitiesInitialized() {
    RENDERINGTHREAD->debugDriver();
    // 启动期预热纹理格式缓存：运行期首次加载 Basis/KTX2 纹理时不再以
    // “查询命令”提交当前半帧（评估文档 10-4）。一次命令覆盖解码器会用到的格式。
    RENDERINGTHREAD->warmupTextureFormatCache();
    if (m_ssboSupportPreset >= 0) {
        // 预设路径：车型/SoC 固定时跳过启动期的跨线程同步查询往返。
        m_isSSBOSupport = m_ssboSupportPreset != 0;
        LOG_I("SSBO support: {} (preset)", m_isSSBOSupport ? "enabled" : "disabled");
    } else {
        m_isSSBOSupport = RENDERINGTHREAD->checkSSBOSupport();
        LOG_I("SSBO support: {} (detected)", m_isSSBOSupport ? "enabled" : "disabled");
    }
    GlobalObject::getInstance().getFontManager()->initialize();
}

void Platform::dispatchEvents(const FrameStateSharedPtr& frameState) {
    bool needRender = false;
    // 原始键盘/字符输入先广播给工具层监听者（编辑器等），不参与 Widget 派发，
    // 也不影响下方按 target 的正常派发。
    if (m_window) {
        for (const auto& touchEvent : frameState->inputEventsManager->getInputEvents()) {
            if (touchEvent.eventType == TOUCH_EVENT_TYPE_KEY_DOWN ||
                touchEvent.eventType == TOUCH_EVENT_TYPE_CHARACTER) {
                m_window->events().onRawKeyboardInput.notify(touchEvent);
            }
        }
    }
    // dispatch event
    for (auto& touchEvent : frameState->inputEventsManager->getInputEvents()) {
        if (touchEvent.target) {
            touchEvent.target->dispatchTouchEvent(touchEvent);
            needRender = true;
        }
    }
    if (!frameState->callAfterTouched.empty()) {
        for (const auto& callback : frameState->callAfterTouched) {
            callback();
        }
        needRender = true;
    }
    if (needRender) {
        REQUESTRENDER;
    }
}

void Platform::updateWidgets(FrameStateSharedPtr frameState) {
    if (m_window) {
        m_window->updateWidgets(frameState);
    }
}

void Platform::lateUpdateWidgets(FrameStateSharedPtr frameState) {
    if (m_window) {
        m_window->lateUpdateWidgets(frameState);
    }
}
}  // namespace morrow
