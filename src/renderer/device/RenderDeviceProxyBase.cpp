//
// Created by lance on 2023/12/8.
// Refactored: old XXXHandle class implementations removed.
//

#include <functional>
#include "RenderDeviceProxyBase.h"
#include "GLRenderDevice.h"

namespace morrow {

//-------------------------------------------------------------------------------------------------------------

RenderDeviceProxyBase::RenderDeviceProxyBase(PlatformSharedPtr platform, const RenderDeviceOptions& options)
    : m_threaded(false), m_quit(false) {
    m_realDevice = std::make_shared<GLRenderDevice>(std::move(platform), options);
}

RenderDeviceProxyBase::~RenderDeviceProxyBase() {
    stopRenderThread();
}

void RenderDeviceProxyBase::stopRenderThread() {
    if (!m_thread)
        return;
    m_quit = true;
    signalThreadToExit();
    m_thread->join();
    m_thread.reset();
}

void RenderDeviceProxyBase::run(bool multithread) {
    m_threaded = multithread;
    if (m_threaded) {
        m_thread = std::make_shared<std::thread>(std::bind(&RenderDeviceProxyBase::runCommand, this));
    }
}

void RenderDeviceProxyBase::runCommand() {
}

} // MORROWGUI
