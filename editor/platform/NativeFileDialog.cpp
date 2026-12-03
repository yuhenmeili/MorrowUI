#include "platform/NativeFileDialog.h"

#include <codecvt>
#include <locale>

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <sstream>

#endif  // _WIN32

namespace {
std::wstring wide(const std::string& text) {
    try {
        std::wstring_convert<std::codecvt_utf8<wchar_t>> converter;
        return converter.from_bytes(text);
    } catch (...) {
        return std::wstring(text.begin(), text.end());
    }
}

#ifdef _WIN32

/// 起始目录 → IShellItem；目录不存在等情况下返回空（对话框改用系统默认位置）。
IShellItem* shellItemForDirectory(const std::filesystem::path& directory) {
    IShellItem* item = nullptr;
    const std::wstring native = directory.wstring();
    if (FAILED(SHCreateItemFromParsingName(native.c_str(), nullptr, IID_IShellItem, reinterpret_cast<void**>(&item))))
        return nullptr;
    return item;
}

std::string describe(HRESULT result) {
    std::ostringstream stream;
    stream << "HRESULT 0x" << std::hex << static_cast<unsigned long>(result);
    return stream.str();
}

#endif  // _WIN32
}  // namespace

namespace morrow::editor {

#ifdef _WIN32

bool showNativeSaveFileDialog(void* ownerWindow, const std::filesystem::path& defaultDirectory, const std::string& suggestedName, const std::string& filterName,
                              const std::string& extension, std::filesystem::path& outPath, std::string& error) {
    outPath.clear();
    error.clear();
    // 编辑器主线程通常未初始化 COM：本调用负责初始化与配对的反初始化；若别的模块已按
    // 不同套间模型初始化（RPC_E_CHANGED_MODE）则沿用其初始化，不做反初始化。
    const HRESULT initResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool uninitializeCom = SUCCEEDED(initResult);
    IFileSaveDialog* dialog = nullptr;
    HRESULT result = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileSaveDialog, reinterpret_cast<void**>(&dialog));
    if (SUCCEEDED(result)) {
        FILEOPENDIALOGOPTIONS options = 0;
        if (SUCCEEDED(dialog->GetOptions(&options))) {
            // FOS_NOCHANGEDIR：对话框不得改动进程当前目录（编辑器依赖 CWD 定位 assets）
            dialog->SetOptions(options | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
        }
        dialog->SetTitle(L"Save Scene As...");
        if (!defaultDirectory.empty()) {
            // SetFolder：每次都从指定目录打开（SetDefaultFolder 只在无访问记忆时生效）
            if (IShellItem* folder = shellItemForDirectory(defaultDirectory)) {
                dialog->SetFolder(folder);
                folder->Release();
            }
        }
        if (!suggestedName.empty())
            dialog->SetFileName(wide(suggestedName).c_str());
        const std::wstring filterLabel = wide(filterName);
        const std::wstring filterPattern = L"*." + wide(extension);
        const COMDLG_FILTERSPEC filters[] = {{filterLabel.c_str(), filterPattern.c_str()}};
        dialog->SetFileTypes(1, filters);
        dialog->SetDefaultExtension(wide(extension).c_str());

        result = dialog->Show(static_cast<HWND>(ownerWindow));
        if (SUCCEEDED(result)) {
            IShellItem* chosen = nullptr;
            result = dialog->GetResult(&chosen);
            if (SUCCEEDED(result)) {
                PWSTR rawPath = nullptr;
                result = chosen->GetDisplayName(SIGDN_FILESYSPATH, &rawPath);
                if (SUCCEEDED(result) && rawPath != nullptr) {
                    outPath = std::filesystem::path(rawPath);
                    CoTaskMemFree(rawPath);
                }
                chosen->Release();
            }
        }
        dialog->Release();
    }
    if (uninitializeCom)
        CoUninitialize();
    // 取消不是错误
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return false;
    if (FAILED(result)) {
        error = "System save dialog failed: " + describe(result);
        return false;
    }
    if (outPath.empty()) {
        error = "System save dialog returned no path";
        return false;
    }
    return true;
}

bool showNativeConfirmDialog(void* ownerWindow, const std::string& title, const std::string& message) {
    const std::wstring nativeTitle = wide(title);
    const std::wstring nativeMessage = wide(message);
    return MessageBoxW(static_cast<HWND>(ownerWindow), nativeMessage.c_str(), nativeTitle.c_str(), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

#else

// 非 Windows 平台：编辑器目前仅支持 Windows（BuildQueue 同），这里给明确失败而非静默。
bool showNativeSaveFileDialog(void*, const std::filesystem::path&, const std::string&, const std::string&, const std::string&, std::filesystem::path& outPath,
                              std::string& error) {
    outPath.clear();
    error = "Native file dialogs are only available on Windows";
    return false;
}

bool showNativeConfirmDialog(void*, const std::string&, const std::string&) {
    return false;
}

#endif  // _WIN32

}  // namespace morrow::editor
