#include "slm/ui/OpenedDocumentShape.h"

#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <cmath>

namespace steplens::slm::ui {
namespace {

TopoDS_Shape copyScaleAndPose(const TopoDS_Shape& worldDocUnits, double lengthUnitToMm,
                              const layout::RigidPoseMm& pose) {
    BRepBuilderAPI_Copy copier(worldDocUnits);
    TopoDS_Shape copied = copier.Shape();
    if (copied.IsNull()) {
        return {};
    }

    if (std::abs(lengthUnitToMm - 1.0) > 1e-15) {
        gp_Trsf scale;
        scale.SetScale(gp_Pnt(0.0, 0.0, 0.0), lengthUnitToMm);
        BRepBuilderAPI_Transform scaled(copied, scale, Standard_True);
        copied = scaled.Shape();
    }

    // 与 transformLocalPointYaw 一致：先绕 Z 偏航，再平移。
    gp_Trsf rotate;
    if (std::abs(pose.yawRadians) > 1e-15) {
        rotate.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), pose.yawRadians);
    }
    gp_Trsf translate;
    translate.SetTranslation(gp_Vec(pose.translation.x, pose.translation.y, pose.translation.z));
    const gp_Trsf combined = translate.Multiplied(rotate);
    BRepBuilderAPI_Transform placed(copied, combined, Standard_True);
    return placed.Shape();
}

model::NodeId resolveNodeId(const model::DocumentModel& document, std::optional<model::NodeId> nodeId) {
    if (nodeId.has_value() && *nodeId < document.nodeCount()) {
        return *nodeId;
    }
    return 0;
}

} // namespace

std::optional<TopoDS_Shape> copyOpenedShapePlacedMm(const model::DocumentModel& document,
                                                    std::optional<model::NodeId> nodeId,
                                                    const layout::RigidPoseMm& poseMm) {
    const double unit = document.lengthUnitToMm();
    if (!(unit > 0.0) || !std::isfinite(unit)) {
        return std::nullopt;
    }
    const model::NodeId id = resolveNodeId(document, nodeId);
    TopoDS_Shape world;
    try {
        world = document.worldShapeOf(id);
    } catch (...) {
        return std::nullopt;
    }
    if (world.IsNull()) {
        return std::nullopt;
    }
    TopoDS_Shape placed = copyScaleAndPose(world, unit, poseMm);
    if (placed.IsNull()) {
        return std::nullopt;
    }
    return placed;
}

std::optional<OpenedDocumentShapeResult> extractOpenedDocumentShapeMm(const model::DocumentModel& document,
                                                                      std::optional<model::NodeId> nodeId,
                                                                      const std::filesystem::path& sourcePath,
                                                                      std::string_view formatTag,
                                                                      double liftZMm) {
    auto aabb = extractOpenedDocumentAabbMm(document, nodeId, sourcePath, formatTag, liftZMm);
    if (!aabb.has_value()) {
        return std::nullopt;
    }
    auto placed = copyOpenedShapePlacedMm(document, nodeId, aabb->suggestedPose);
    if (!placed.has_value()) {
        return std::nullopt;
    }
    OpenedDocumentShapeResult out;
    out.aabb = std::move(*aabb);
    out.placedShapeMm = std::move(*placed);
    out.aabb.rotationLimitNote =
        "world-shape-copy;explicit-pose;no-silent-yaw-from-general-assembly-trsf;not-real-mesh-two-pass;"
        "slice-opens-part-not-compensation";
    return out;
}

} // namespace steplens::slm::ui
