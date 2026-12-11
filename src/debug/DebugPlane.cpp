//
// Created by 0060328 on 25-10-27.
//

#include "DebugPlane.h"

#include "morrow/base/Scene2D.h"
#include "morrow/BatchStatistics.h"
#include "morrow/base/Transform.h"
#include "morrow/elements/MRLabel.h"
#include "FontManager.h"
#include "GlobalObject.h"

namespace morrow {
void DebugPlane::initialize(std::shared_ptr<Scene2D> root) {
    if (!root) {
        return;
    }

    m_frameLabel = std::make_shared<MRLabel>();
    auto fpsTextTransform = m_frameLabel->getComponent<Transform>();
    fpsTextTransform->setPosition(Vector3(0.0f, 0.0f, 0.0f));
    fpsTextTransform->setSize(Vector3(100.0f, 50.0f, 0.0f));

    m_frameLabel->setText( L"0");
    m_frameLabel->setFontColor(1.0f, 0.0f, 0.0f, 1.0f);
    m_frameLabel->setDisplayLayer(10);

    root->addChild(m_frameLabel);


    m_batchLabel = std::make_shared<MRLabel>();
    auto batchTextTransform = m_batchLabel->getComponent<Transform>();
    batchTextTransform->setPosition(Vector3(200.0f, 0.0f, 0.0f));
    batchTextTransform->setSize(Vector3(900.0f, 50.0f, 0.0f));

    m_batchLabel->setText(L"Batch statistics unavailable");
    m_batchLabel->setFontColor(0.0f, 0.0f, 1.0f, 1.0f);
    m_batchLabel->setDisplayLayer(10);

    root->addChild(m_batchLabel);

    // 字体子系统统计（FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md §4.12）
    m_fontLabel = std::make_shared<MRLabel>();
    auto fontTextTransform = m_fontLabel->getComponent<Transform>();
    fontTextTransform->setPosition(Vector3(1250.0f, 0.0f, 0.0f));
    fontTextTransform->setSize(Vector3(700.0f, 50.0f, 0.0f));
    m_fontLabel->setText(L"Font statistics unavailable");
    m_fontLabel->setFontColor(0.0f, 0.55f, 0.2f, 1.0f);
    m_fontLabel->setDisplayLayer(10);
    m_fontLabel->setFontSize(16.0f);
    root->addChild(m_fontLabel);

    applyVisibility();
}

void DebugPlane::update(std::shared_ptr<FrameState> frame_state) {
    if (!m_visible || !frame_state || !m_frameLabel || !m_batchLabel) {
        return;
    }

    m_frameLabel->setText(L"FPS: " + std::to_wstring(frame_state->fps));
    const auto& stats = *frame_state->batchStatistics;
    const auto breakCount = [&stats](BatchBreakReason reason) {
        return stats.breakReasonCounts[static_cast<size_t>(reason)];
    };
    m_batchLabel->setText(
        L"Items:" + std::to_wstring(stats.renderItemCount) +
        L" Batches:" + std::to_wstring(stats.batchCount) +
        L" Draws:" + std::to_wstring(frame_state->drawCallCount) +
        L" BatchDraws:" + std::to_wstring(stats.batchDrawCallCount) +
        L" SSBO:" + std::to_wstring(stats.ssboBatchCount) +
        L" Std:" + std::to_wstring(stats.standardBatchCount) +
        L" Cache:" + std::to_wstring(stats.cacheHitCount) +
        L"/" + std::to_wstring(stats.cacheMissCount) +
        L" Fallback:" + std::to_wstring(stats.ssboFallbackBatchCount) +
        (stats.backdropQuadCount > 0
             ? L" Blur:" + std::to_wstring(stats.backdropQuadCount) + L"q/" + std::to_wstring(stats.backdropDrawCallCount) + L"d"
             : L"") +
        L" Break[L/M/G/O]:" +
        std::to_wstring(breakCount(BatchBreakReason::DisplayLayer)) + L"/" +
        std::to_wstring(breakCount(BatchBreakReason::MaterialState)) + L"/" +
        std::to_wstring(breakCount(BatchBreakReason::Geometry)) + L"/" +
        std::to_wstring(breakCount(BatchBreakReason::OrderBarrier)));

    // 字体统计：请求/命中、就绪/失败、页与回收、子区域上传量
    if (m_fontLabel) {
        if (const auto fontManager = GlobalObject::getInstance().getFontManager()) {
            const auto& fontStats = fontManager->GetStatistics();
            m_fontLabel->setText(
                L"Font Req:" + std::to_wstring(fontStats.glyphRequests) +
                L" Hit:" + std::to_wstring(fontStats.glyphCacheHits) +
                L" Ready:" + std::to_wstring(fontStats.glyphReadyTotal) +
                L" Failed:" + std::to_wstring(fontStats.glyphFailedTotal) +
                L" Sync:" + std::to_wstring(fontStats.mainThreadGenerateCalls) +
                L" Pages:" + std::to_wstring(fontStats.pageCount) +
                L"(+" + std::to_wstring(fontStats.pagesCreated) +
                L",-recycled:" + std::to_wstring(fontStats.pagesRecycled) + L")" +
                L" Upload:" + std::to_wstring(fontStats.uploadCount) +
                L"/" + std::to_wstring(fontStats.uploadBytes) + L"B" +
                L" QPeak:" + std::to_wstring(fontStats.pendingRequestPeak));
        }
    }
}

void DebugPlane::setVisible(bool visible) {
    if (m_visible == visible) {
        return;
    }
    m_visible = visible;
    applyVisibility();
}

void DebugPlane::toggleVisible() {
    setVisible(!m_visible);
}

bool DebugPlane::isVisible() const {
    return m_visible;
}

void DebugPlane::applyVisibility() {
    if (m_frameLabel) {
        m_frameLabel->setVisible(m_visible);
    }
    if (m_batchLabel) {
        m_batchLabel->setVisible(m_visible);
    }
    if (m_fontLabel) {
        m_fontLabel->setVisible(m_visible);
    }
}
} // morrow
