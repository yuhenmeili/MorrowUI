#ifndef MORROW_EDITOR_NATIVE_FILE_DIALOG_H
#define MORROW_EDITOR_NATIVE_FILE_DIALOG_H

#include <filesystem>
#include <string>

namespace morrow::editor {
/// 系统原生"另存为"对话框（Windows 为 IFileSaveDialog）。ownerWindow 为宿主窗口的
/// 原生句柄（Window::nativeHandle，可为空）；起始目录 defaultDirectory（不存在则
/// 用系统默认位置）；suggestedName 为预填文件名（可空）；filterName / extension
/// 为文件类型过滤与自动补全的扩展名（不带点）。
/// 用户取消返回 false 且 error 为空；出错时 error 说明原因。
bool showNativeSaveFileDialog(void* ownerWindow, const std::filesystem::path& defaultDirectory, const std::string& suggestedName, const std::string& filterName,
                              const std::string& extension, std::filesystem::path& outPath, std::string& error);

/// 系统原生确认框（是/否，默认焦点在"否"）；返回用户是否选择"是"。
bool showNativeConfirmDialog(void* ownerWindow, const std::string& title, const std::string& message);
}  // namespace morrow::editor

#endif  // MORROW_EDITOR_NATIVE_FILE_DIALOG_H
