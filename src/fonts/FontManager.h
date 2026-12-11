#ifndef FONT_MANAGER_H_
#define FONT_MANAGER_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "morrow/FontInfo.h"
#include "morrow/FontStatistics.h"

namespace morrow
{
class DynamicFont;
class GlyphWorker;

// 内部入口：实现层获取动态字体（DynamicFont 不进入公共 API）。
namespace fonts_internal {
std::shared_ptr<DynamicFont> getFont(const std::string& fontName);
}

/// 字体管理器（引擎内部；应用经 Engine::addFonts/FontInfo 注册字体）。
/// 内部实现（DynamicFont / stb_truetype / GlyphWorker）经 pimpl 隐藏，
/// 动态字体句柄不出公共接口。
///
/// 异步生成的帧循环协作（FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md §4.7）：
///   帧首 applyAsyncResults()：取走工线程完成队列，字形落盘置 Ready / Failed；
///   帧末 dispatchPendingRequests()：本帧积累的请求一次性入队工线程；
///   工线程完成时经唤醒回调 requestRender（按需渲染模式下补出帧）。
class FontManager
{
public:
    FontManager();

    ~FontManager();

    FontManager(const FontManager&) = delete;
    FontManager& operator=(const FontManager&) = delete;

    /// 引擎默认字体加载开关。应用通过 addFonts 提供自己的字体时可置 false，
    /// 跳过默认字体（约 8.4MB）的读盘与驻留。须在 initialize() 前调用。
    void setDefaultFontEnabled(bool enabled);

    /// 字形工线程数；<=0 为同步模式（GetGlyph 内联生成，调试 / 单核 / 自动化）。
    /// 只在首次调用时生效（须在 initialize()/addFonts() 前配置）。
    void setGlyphWorkerThreads(int count);

    /// 字形结果入队后的唤醒回调（工线程调用，须线程安全；引擎注入 requestRender）。
    void setGlyphWakeCallback(std::function<void()> callback);

    /// 帧首挂点：取走工线程完成队列并落盘（字形置 Ready / Failed）。
    void applyAsyncResults();

    /// 帧末挂点：把本帧各字体积累的生成请求一次性派发给工线程。
    void dispatchPendingRequests();

    /// 关停协议阶段 2 首行调用：停止工线程（join）后再拆除字体与页纹理。幂等。
    void shutdown();

    /// 预生成首屏文案的字形（渲染循环开始前调用，消除"文字逐步补齐"）；
    /// 异步模式下立即派发。自动化截图 / 断言也可直接用同步模式。
    void prewarmGlyphs(const std::string& fontName, const std::wstring& text, float fontSize = 32.0f);

    /// 累计统计（汇总全部字体；调用时重算缓存并返回只读视图）。
    const FontStatistics& GetStatistics();

    /// 在工作线程预读默认字体文件字节，与 EGL 初始化等启动任务并行。
    /// initialize() 时汇合（通常已读完，无额外等待）。幂等；仅默认字体受益。
    void preloadDefaultFontAsync();

    void initialize();

    void addFonts(const std::vector<FontInfo>& fontsConfig);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;

    friend std::shared_ptr<DynamicFont> fonts_internal::getFont(const std::string&);
};

using FontManagerSharedPtr = std::shared_ptr<FontManager>;

}
#endif /* FONT_MANAGER_H_ */
