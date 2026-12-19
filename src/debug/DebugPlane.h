//
// Created by 0060328 on 25-10-27.
//

#ifndef DEBUGPLANE_H
#define DEBUGPLANE_H
#include "morrow/base/Scene2D.h"
#include <memory>

namespace morrow {
struct FrameState;
class MRLabel;

class DebugPlane {
public:
    void initialize(std::shared_ptr<Scene2D> root);

    void update(std::shared_ptr<FrameState> frame_state);

    void setVisible(bool visible);

    void toggleVisible();

    [[nodiscard]] bool isVisible() const;

private:
    void applyVisibility();

    std::shared_ptr<MRLabel> m_frameLabel;

    std::shared_ptr<MRLabel> m_batchLabel;

    std::shared_ptr<MRLabel> m_fontLabel;

    bool m_visible = false;
};

} // morrow

#endif //DEBUGPLANE_H
