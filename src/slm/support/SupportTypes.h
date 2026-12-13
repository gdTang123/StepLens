#pragma once

#include "slm/layout/LayoutTypes.h"

#include <string>

namespace steplens::slm::support {

// 第一期可编辑支撑：规则棱柱（盒体）定义。不冒称 STL 网格或 BuildStar 支撑角色。
// 方案 Q：单根仍可为棱柱/块体，但 opened 第二遍布置须来自补偿实体离散三角面。
struct SupportDefinition {
    std::string id;
    layout::LocalAabbMm localBox;
    layout::RigidPoseMm pose;
    bool suppressed = false;
};

// 附着带（毫米）：支撑顶面与零件底面允许的接触厚度；超出则视为明显交叉。
inline constexpr double kAttachmentBandMm = 0.5;

// 方案 Q 正向最小标记（成功路径可检索；失败/回退不得写）。
inline constexpr const char* kRealCompensationMeshSupportMin = "real-compensation-mesh-support-min";
inline constexpr const char* kCompensationSolidMeshDriven = "compensation-solid-mesh-driven";
inline constexpr const char* kNotRealCompensationMeshSupport = "not-real-compensation-mesh-support";

// 方案 R 第一遍正向最小标记（与第二遍区分；失败/回退规则棱柱不得写正向）。
inline constexpr const char* kRealFirstPassMeshSupportMin = "real-first-pass-mesh-support-min";
inline constexpr const char* kOpenedPlacedShapeMeshDriven = "opened-placed-shape-mesh-driven";
inline constexpr const char* kNotRealFirstPassMeshSupport = "not-real-first-pass-mesh-support";

[[nodiscard]] inline layout::WorldAabbMm worldAabbOf(const SupportDefinition& support) {
    return layout::worldAabbFromLocalYaw(support.localBox, support.pose);
}

} // namespace steplens::slm::support
