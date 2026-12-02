#pragma once

#include "slm/layout/LayoutTypes.h"

#include <string>

namespace steplens::slm::support {

// 第一期可编辑支撑：规则棱柱（盒体）定义。不冒称 STL 网格或 BuildStar 支撑角色。
struct SupportDefinition {
    std::string id;
    layout::LocalAabbMm localBox;
    layout::RigidPoseMm pose;
    bool suppressed = false;
};

// 附着带（毫米）：支撑顶面与零件底面允许的接触厚度；超出则视为明显交叉。
inline constexpr double kAttachmentBandMm = 0.5;

[[nodiscard]] inline layout::WorldAabbMm worldAabbOf(const SupportDefinition& support) {
    return layout::worldAabbFromLocalYaw(support.localBox, support.pose);
}

} // namespace steplens::slm::support
