#pragma once

#include "model/DocumentModel.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/ui/OpenedDocumentAabb.h"

#include <TopoDS_Shape.hxx>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace steplens::slm::ui {

// 已打开 STEP/IGES 的工艺自有形体拷贝（成形板系，毫米）。
// 先拷贝再变换，不与活 DocumentModel 共享 TShape；不对活文档跑 Tessellator::run。
struct OpenedDocumentShapeResult {
    TopoDS_Shape placedShapeMm;
    OpenedDocumentAabbResult aabb;
};

// 只读 worldShapeOf（叶可选，否则根 0）→ 拷贝 → ×lengthUnitToMm → 显式 RigidPoseMm。
// 变换数学与 transformLocalPointYaw / worldAabbFromLocalYaw 一致；不静默截偏航。
[[nodiscard]] std::optional<OpenedDocumentShapeResult>
extractOpenedDocumentShapeMm(const model::DocumentModel& document, std::optional<model::NodeId> nodeId,
                             const std::filesystem::path& sourcePath, std::string_view formatTag,
                             double liftZMm = kDefaultOpenedLiftZMm);

// 在已算出的 AABB/位姿上，对指定节点取出成形板系毫米形体拷贝（供自定义位姿验收）。
[[nodiscard]] std::optional<TopoDS_Shape> copyOpenedShapePlacedMm(const model::DocumentModel& document,
                                                                  std::optional<model::NodeId> nodeId,
                                                                  const layout::RigidPoseMm& poseMm);

} // namespace steplens::slm::ui
