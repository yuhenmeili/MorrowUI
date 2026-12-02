//
// SceneDumper — 运行期场景 dump（诊断）。
//
// 触发通道：外部触发文件（consumeTriggerFile，QNX 现场诊断用，替代信号
// 通道——信号处置是进程级的，劫持/被劫持宿主 handler 且 QNX 无 SA_RESTART，
// 稳定性要求下不可取）、Engine::requestSceneDump、Engine::writeSceneDump /
// demo 按钮。收到请求后由 Engine 主循环在主线程执行一次性遍历：Scene2D
// 根下 Widget 树 → JSON（类型/名称/显隐/变换/组件列表/控件详情），文件名
// 带时间戳+帧号落盘。只读遍历 + 写盘，不建立常驻场景快照副本。
//

#include "debug/SceneDumper.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <codecvt>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <typeinfo>

#include <sys/stat.h> // stat / _stat / S_ISREG（Windows 与 POSIX 分支都需要）
#if defined(_WIN32)
#include <process.h> // _getpid
#else
#include <unistd.h>   // getpid / unlink
#endif

#include "morrow/base/MeshRenderer.h"
#include "morrow/base/Transform.h"
#include "morrow/base/UIWidget.h"
#include "morrow/elements/MRLabel.h"
#include "morrow/elements/MRProgressBar.h"
#include "morrow/elements/MRRichTextLabel.h"
#include "morrow/elements/MRScrollBar.h"
#include "morrow/elements/MRSelectableButton.h"
#include "morrow/elements/MRSlider.h"
#include "morrow/elements/MRSpinBox.h"
#include "morrow/elements/MRTextEdit.h"
#include "morrow/utils/Log.h"

namespace morrow {
namespace sceneDump {
namespace {

std::atomic<bool> g_dumpRequested{false};

/// 触发文件删除失败（权限等）后置位：禁用轮询，防止每帧重 dump 刷盘。
std::atomic<bool> g_triggerPollDisabled{false};

std::string currentTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t value = std::chrono::system_clock::to_time_t(now);
    std::tm localTime{};
#if defined(_WIN32)
    localtime_s(&localTime, &value);
#else
    localtime_r(&value, &localTime);
#endif
    std::ostringstream stream;
    stream << std::put_time(&localTime, "%Y-%m-%dT%H:%M:%S");
    return stream.str();
}

std::string escapeJson(const std::string& value) {
    std::ostringstream stream;
    for (const unsigned char ch : value) {
        switch (ch) {
            case '"':
                stream << "\\\"";
                break;
            case '\\':
                stream << "\\\\";
                break;
            case '\b':
                stream << "\\b";
                break;
            case '\f':
                stream << "\\f";
                break;
            case '\n':
                stream << "\\n";
                break;
            case '\r':
                stream << "\\r";
                break;
            case '\t':
                stream << "\\t";
                break;
            default:
                if (ch < 0x20) {
                    stream << "\\u"
                           << std::hex << std::setw(4) << std::setfill('0')
                           << static_cast<int>(ch)
                           << std::dec << std::setw(0);
                } else {
                    stream << static_cast<char>(ch);
                }
                break;
        }
    }
    return stream.str();
}

std::string wsToUtf8(const std::wstring& text) {
    try {
        std::wstring_convert<std::codecvt_utf8<wchar_t>, wchar_t> converter;
        return converter.to_bytes(text);
    } catch (...) {
        return {};
    }
}

const char* boolText(bool value) {
    return value ? "true" : "false";
}

/// dump 文件名：scene-dump-<yyyymmdd-HHMMSS>-frame-<N>.json，重名追加
/// -1/-2…（帧号每次启动会归零，文件名带时间戳避免跨启动覆盖）。
std::filesystem::path makeTaggedDumpPath(const std::string& directory, uint64_t frame) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t value = std::chrono::system_clock::to_time_t(now);
    std::tm localTime{};
#if defined(_WIN32)
    localtime_s(&localTime, &value);
#else
    localtime_r(&value, &localTime);
#endif
    std::ostringstream stem;
    stem << "scene-dump-" << std::put_time(&localTime, "%Y%m%d-%H%M%S")
         << "-frame-" << frame;

    const std::filesystem::path dir(directory);
    auto candidate = dir / (stem.str() + ".json");
    std::error_code error;
    for (uint32_t sequence = 1; std::filesystem::exists(candidate, error) && !error; ++sequence) {
        candidate = dir / (stem.str() + "-" + std::to_string(sequence) + ".json");
    }
    return candidate;
}

void writeVector2(std::ostream& out, const Vector2& value) {
    out << "[" << value.x << ", " << value.y << "]";
}

void writeVector3(std::ostream& out, const Vector3& value) {
    out << "[" << value.x << ", " << value.y << ", " << value.z << "]";
}

void writeVector4(std::ostream& out, const Vector4& value) {
    out << "[" << value.x << ", " << value.y << ", " << value.z << ", " << value.w << "]";
}

/// 四元数 → 欧拉角（度，ZYX 序）。派生值，便于现场直读；旋转以
/// rotationQuat 为准。
Vector3 eulerDegreesFromQuaternion(const Quaternion& rotation) {
    const double x = rotation.x;
    const double y = rotation.y;
    const double z = rotation.z;
    const double w = rotation.w;
    const double radianToDegree = 57.29577951308232;

    const double sinRollCosp = 2.0 * (w * x + y * z);
    const double cosRollCosp = 1.0 - 2.0 * (x * x + y * y);
    const double roll = std::atan2(sinRollCosp, cosRollCosp);

    const double sinPitch = 2.0 * (w * y - z * x);
    const double pitch = std::abs(sinPitch) >= 1.0
                             ? std::copysign(1.5707963267948966, sinPitch)
                             : std::asin(sinPitch);

    const double sinYawCosp = 2.0 * (w * z + x * y);
    const double cosYawCosp = 1.0 - 2.0 * (y * y + z * z);
    const double yaw = std::atan2(sinYawCosp, cosYawCosp);

    return Vector3(static_cast<float>(roll * radianToDegree),
                   static_cast<float>(pitch * radianToDegree),
                   static_cast<float>(yaw * radianToDegree));
}

void writeTransform(std::ostream& out, Widget& widget, const std::string& pad) {
    const auto transform = widget.getComponent<Transform>();
    if (!transform) {
        out << pad << "  \"transform\": null,\n";
        out << pad << "  \"worldPosition\": null,\n";
        return;
    }
    const auto position = transform->getPosition();
    const auto size = transform->getSize();
    const auto scale = transform->getScale();
    const auto rotation = transform->getRotation();
    const auto euler = eulerDegreesFromQuaternion(rotation);
    const auto pivot = transform->getPivot();
    const auto anchor = transform->getAnchor();
    const auto anchorOffset = transform->getAnchorOffset();
    auto worldMatrix = transform->getWorldMatrix(); // 值拷贝：getTranslation 非 const 方法
    const auto worldPosition = worldMatrix.getTranslation();

    out << pad << "  \"transform\": {\n";
    out << pad << "    \"position\": ";
    writeVector3(out, position);
    out << ",\n";
    out << pad << "    \"size\": ";
    writeVector3(out, size);
    out << ",\n";
    out << pad << "    \"scale\": ";
    writeVector3(out, scale);
    out << ",\n";
    out << pad << "    \"rotationQuat\": [" << rotation.x << ", " << rotation.y
        << ", " << rotation.z << ", " << rotation.w << "],\n";
    out << pad << "    \"rotationEulerDeg\": ";
    writeVector3(out, euler);
    out << ",\n";
    out << pad << "    \"pivot\": ";
    writeVector3(out, pivot);
    out << ",\n";
    out << pad << "    \"anchor\": [" << anchor.min.x << ", " << anchor.min.y
        << ", " << anchor.max.x << ", " << anchor.max.y << "],\n";
    out << pad << "    \"anchorOffset\": ";
    writeVector4(out, anchorOffset);
    out << ",\n";
    out << pad << "    \"anchorEnabled\": " << boolText(transform->isAnchorEnabled()) << "\n";
    out << pad << "  },\n";
    out << pad << "  \"worldPosition\": ";
    writeVector3(out, worldPosition);
    out << ",\n";
}

void writeBoundingBox(std::ostream& out, const std::string& key, const Math::Rect& rect, const std::string& pad) {
    out << pad << "  \"" << key << "\": {\"tl\": ";
    writeVector2(out, rect.GetTL());
    out << ", \"size\": ";
    writeVector2(out, rect.GetSize());
    out << "}";
}

void writeAlpha(std::ostream& out, Widget& widget, const std::string& pad) {
    const auto meshRenderer = widget.getComponent<MeshRenderer>();
    if (meshRenderer && meshRenderer->getMaterial()) {
        out << pad << "  \"alpha\": "
            << meshRenderer->getMaterial()->getFloatOr("alpha", 1.0f) << ",\n";
    }
}

void writeComponents(std::ostream& out, Widget& widget, const std::string& pad) {
    const auto manager = widget.getComponentManager();
    out << pad << "  \"components\": [";
    bool firstComponent = true;
    if (manager) {
        for (const auto& component : manager->getAllComponents()) {
            if (!component) continue;
            if (!firstComponent) out << ", ";
            firstComponent = false;
            std::string typeName = component->getComponentTypeName();
            if (typeName.empty()) typeName = typeid(*component).name();
            out << "\n" << pad << "    {\"type\": \"" << escapeJson(typeName)
                << "\", \"enabled\": " << boolText(component->isEnabled()) << "}";
        }
    }
    if (!firstComponent) {
        out << "\n" << pad << "  ],\n";
    } else {
        out << "],\n";
    }
}

/// 控件级详情（有 getter 的已知控件才输出对应键）。
void writeExtras(std::ostream& out, Widget& widget, const std::string& pad) {
    std::ostringstream extras;
    auto addString = [&extras](const char* key, const std::string& value) {
        extras << (extras.tellp() > 0 ? ", " : "")
               << "\"" << key << "\": \"" << escapeJson(value) << "\"";
    };
    auto addBool = [&extras](const char* key, bool value) {
        extras << (extras.tellp() > 0 ? ", " : "")
               << "\"" << key << "\": " << boolText(value);
    };
    auto addFloat = [&extras](const char* key, float value) {
        extras << (extras.tellp() > 0 ? ", " : "")
               << "\"" << key << "\": " << value;
    };
    auto addDouble = [&extras](const char* key, double value) {
        extras << (extras.tellp() > 0 ? ", " : "")
               << "\"" << key << "\": " << value;
    };

    if (auto* label = dynamic_cast<MRLabel*>(&widget)) {
        addString("text", wsToUtf8(label->getText()));
    }
    if (auto* richText = dynamic_cast<MRRichTextLabel*>(&widget)) {
        addString("text", wsToUtf8(richText->getText()));
    }
    if (auto* textEdit = dynamic_cast<MRTextEdit*>(&widget)) {
        addString("text", wsToUtf8(textEdit->getText()));
    }
    if (auto* selectable = dynamic_cast<MRSelectableButton*>(&widget)) {
        addBool("checked", selectable->isChecked());
    }
    if (auto* slider = dynamic_cast<MRSlider*>(&widget)) {
        addFloat("value", slider->getValue());
    } else if (auto* scrollBar = dynamic_cast<MRScrollBar*>(&widget)) {
        addFloat("value", scrollBar->getValue());
    } else if (auto* spinBox = dynamic_cast<MRSpinBox*>(&widget)) {
        addDouble("value", spinBox->getValue());
    }
    if (auto* progressBar = dynamic_cast<MRProgressBar*>(&widget)) {
        addFloat("progress", progressBar->getProgress());
    }

    if (extras.tellp() > 0) {
        out << pad << "  \"extras\": {" << extras.str() << "},\n";
    }
}

void writeWidgetNode(std::ostream& out, const std::shared_ptr<Widget>& widget, int depth) {
    const std::string pad(static_cast<size_t>(depth) * 2, ' ');
    out << pad << "{\n";
    out << pad << "  \"uuid\": \"" << escapeJson(widget->getUuid()) << "\",\n";
    out << pad << "  \"type\": \"" << escapeJson(widget->getWidgetType()) << "\",\n";
    out << pad << "  \"name\": \"" << escapeJson(widget->getWidgetName()) << "\",\n";
    out << pad << "  \"visible\": " << boolText(widget->getVisible()) << ",\n";
    out << pad << "  \"visibleSelf\": " << boolText(widget->getSelfVisible()) << ",\n";
    out << pad << "  \"displayLayer\": " << widget->getDisplayLayer() << ",\n";
    writeAlpha(out, *widget, pad);

    // 包围盒（UIWidget 才有；世界系中心原点 Y 向上 / 屏幕像素左上原点）
    if (auto* uiWidget = dynamic_cast<UIWidget*>(widget.get())) {
        writeBoundingBox(out, "worldAABB", uiWidget->getWorldSpaceAABB(), pad);
        out << ",\n";
        writeBoundingBox(out, "screenAABB", uiWidget->getScreenSpaceAABB(), pad);
        out << ",\n";
    } else {
        out << pad << "  \"worldAABB\": null,\n";
        out << pad << "  \"screenAABB\": null,\n";
    }

    writeTransform(out, *widget, pad);
    writeComponents(out, *widget, pad);
    writeExtras(out, *widget, pad);

    const auto& children = widget->m_children;
    if (children.empty()) {
        out << pad << "  \"children\": []\n";
    } else {
        out << pad << "  \"children\": [\n";
        for (size_t index = 0; index < children.size(); ++index) {
            writeWidgetNode(out, children[index], depth + 1);
            out << (index + 1 < children.size() ? ",\n" : "\n");
        }
        out << pad << "  ]\n";
    }
    out << pad << "}";
}

} // namespace

uint32_t processId() {
#if defined(_WIN32)
    return static_cast<uint32_t>(_getpid());
#else
    return static_cast<uint32_t>(getpid());
#endif
}

bool consumeTriggerFile(const std::string& directory) {
    if (directory.empty() || g_triggerPollDisabled.load(std::memory_order_relaxed)) {
        return false;
    }

    // 直接用 POSIX stat/unlink 而非 std::filesystem：QNX 7.1 的 filesystem
    // 拆在独立 libc++fs 且运行时行为不如系统调用可预期，热路径（每帧）用
    // 内核直接语义更稳。
    // trigger = 广播（该目录下所有启用 dump 的进程都响应）；
    // trigger-<pid> = 寻址（仅本进程）。多实例并发消费同一触发文件时，
    // unlink 可能被先到的实例抢先成功，ENOENT 不视为错误。
    std::string prefix = directory;
    if (prefix.back() != '/') {
        prefix += '/';
    }
    const std::string paths[] = {
        prefix + "trigger",
        prefix + "trigger-" + std::to_string(processId()),
    };
    for (const std::string& path : paths) {
#if defined(_WIN32)
        struct _stat status {};
        if (_stat(path.c_str(), &status) != 0) {
#else
        struct stat status {};
        if (::stat(path.c_str(), &status) != 0) {
#endif
            if (errno != ENOENT) {
                // 非"文件不存在"的 stat 失败（权限等）：告警一次，继续轮询
                LOG_W("scene dump: stat {} failed: {} (errno {})",
                      path, std::strerror(errno), errno);
            }
            continue;
        }
        if (!S_ISREG(status.st_mode)) {
            continue; // 目录/设备等非普通文件，忽略
        }
        if (::unlink(path.c_str()) != 0 && errno != ENOENT) {
            g_triggerPollDisabled.store(true, std::memory_order_relaxed);
            LOG_E("scene dump: trigger file {} not removable ({}); polling disabled",
                  path, std::strerror(errno));
            return false;
        }
        LOG_I("scene dump: triggered by {}", path);
        return true;
    }
    return false;
}

void requestDump() {
    g_dumpRequested.store(true, std::memory_order_relaxed);
}

bool consumeRequest() {
    return g_dumpRequested.exchange(false, std::memory_order_relaxed);
}

bool writeSceneDump(const std::vector<std::shared_ptr<Window>>& windows,
                    uint64_t frame,
                    const std::string& directory) {
    if (directory.empty()) return false;

    std::error_code fsError;
    std::filesystem::create_directories(directory, fsError);
    if (fsError && !std::filesystem::is_directory(directory)) {
        LOG_E("scene dump: failed to create directory {}: {}", directory, fsError.message());
        return false;
    }

    const auto outputPath = makeTaggedDumpPath(directory, frame);
    std::ofstream output(outputPath, std::ios::trunc);
    if (!output.is_open()) {
        LOG_E("scene dump: failed to open {}", outputPath.string());
        return false;
    }

    output << "{\n";
    output << "  \"schema\": \"morrow-scene-dump-1\",\n";
    output << "  \"timestamp\": \"" << escapeJson(currentTimestamp()) << "\",\n";
    output << "  \"frame\": " << frame << ",\n";
    output << "  \"windows\": [";
    bool firstWindow = true;
    for (const auto& window : windows) {
        if (!window) continue;
        if (!firstWindow) output << ",";
        firstWindow = false;
        output << "\n    {\n";
        output << "      \"displayId\": " << window->displayId() << ",\n";
        const auto framebuffer = window->framebufferSize();
        output << "      \"framebufferSize\": [" << framebuffer.x << ", "
               << framebuffer.y << "],\n";
        const auto root = window->scene2D();
        if (root) {
            output << "      \"root\":\n";
            writeWidgetNode(output, root, 3);
            output << "\n";
        } else {
            output << "      \"root\": null\n";
        }
        output << "    }";
    }
    if (!firstWindow) output << "\n  ";
    output << "]\n}\n";
    output.flush();
    if (!output.good()) {
        LOG_E("scene dump: failed to write {}", outputPath.string());
        return false;
    }
    LOG_I("Scene dump written: {}", outputPath.string());
    return true;
}

} // namespace sceneDump
} // namespace morrow
