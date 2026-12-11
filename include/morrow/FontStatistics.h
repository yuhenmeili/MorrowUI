//
// FontStatistics — 字体子系统累计统计（公共只读视图）。
//
// 见 docs/road_map/FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md §4.12。
// 全部计数在主线程写入；经 Engine::getFontStatistics() 只读暴露，
// 并接入调试覆盖层（F3）。数值为自引擎启动起的累计值。
//

#ifndef MORROW_FONTSTATISTICS_H
#define MORROW_FONTSTATISTICS_H

#include <cstdint>

namespace morrow {

struct FontStatistics {
    // 字形
    uint64_t glyphRequests = 0;           // 缓存未命中并请求生成
    uint64_t glyphCacheHits = 0;          // 缓存命中
    uint64_t glyphReadyTotal = 0;         // 累计就绪落盘（含同步模式）
    uint64_t glyphFailedTotal = 0;        // 累计失败 / 过期
    uint64_t mainThreadGenerateCalls = 0; // 主线程内联生成次数（异步模式恒为 0）
    // 页与上传
    uint32_t pageCount = 0;               // 当前页总数（全部字体合计）
    uint64_t pagesCreated = 0;
    uint64_t pagesRecycled = 0;
    uint64_t uploadCount = 0;             // 子区域上传次数
    uint64_t uploadBytes = 0;             // 子区域上传字节
    // 队列
    uint64_t pendingRequestPeak = 0;      // 单字体待派发请求长度峰值
};

} // namespace morrow

#endif //MORROW_FONTSTATISTICS_H
