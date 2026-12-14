#pragma once

#include "model/DocumentModel.h"
#include "slm/layout/LayoutTypes.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace steplens::slm::ui {

// 默认正 Z 抬离（毫米）。可配置；不得把写死 (10,10,5) 当成任意真实盒的唯一位姿。
inline constexpr double kDefaultOpenedLiftZMm = 5.0;

// 已打开 STEP/IGES 文档的只读 AABB 摘要（毫米）。工艺几何不写入 DocumentModel。
// 一般装配旋转不得静默截成偏航：非纯 Z 时只用已是世界系的 AABB，再施加显式平移/偏航。
struct OpenedDocumentAabbResult {
    layout::LocalAabbMm localBoxMm;
    layout::RigidPoseMm suggestedPose;
    std::string partId;
    std::string openFormat;
    std::filesystem::path sourcePath;
    // 诚实限制旁证：世界系 AABB + 显式位姿；不从一般齐次静默抽偏航。
    std::string rotationLimitNote = "world-aabb-only;explicit-pose;no-silent-yaw-from-general-assembly-trsf";
};

// 从已打开 DocumentModel 取 B-Rep 包围盒 × lengthUnitToMm()，并给出建议第一遍位姿。
// nodeId 缺省（或越界）时用 document.worldBox()。过大盒子不静默截断硬塞进包络。
// liftZMm>0：建议位姿使世界 zmin = liftZMm（正 Z 抬离）；liftZMm<=0：故意不抬离，世界 zmin<=0。
[[nodiscard]] std::optional<OpenedDocumentAabbResult>
extractOpenedDocumentAabbMm(const model::DocumentModel& document, std::optional<model::NodeId> nodeId,
                            const std::filesystem::path& sourcePath, std::string_view formatTag,
                            double liftZMm = kDefaultOpenedLiftZMm);

[[nodiscard]] std::string openedPartIdForFormat(std::string_view formatTag);

} // namespace steplens::slm::ui
