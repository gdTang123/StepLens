#include "slm/ui/OpenedDocumentAabb.h"

#include "slm/geom/BuildEnvelope.h"

#include <Bnd_Box.hxx>

#include <cctype>
#include <cmath>

namespace steplens::slm::ui {
namespace {

std::string lowerAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

bool boxToLocalAabbMm(const Bnd_Box& box, double lengthUnitToMm, layout::LocalAabbMm* out) {
    if (out == nullptr || box.IsVoid() || !(lengthUnitToMm > 0.0) || !std::isfinite(lengthUnitToMm)) {
        return false;
    }
    const gp_Pnt low = box.CornerMin();
    const gp_Pnt high = box.CornerMax();
    const double minX = low.X() * lengthUnitToMm;
    const double minY = low.Y() * lengthUnitToMm;
    const double minZ = low.Z() * lengthUnitToMm;
    const double maxX = high.X() * lengthUnitToMm;
    const double maxY = high.Y() * lengthUnitToMm;
    const double maxZ = high.Z() * lengthUnitToMm;
    if (!std::isfinite(minX) || !std::isfinite(minY) || !std::isfinite(minZ) || !std::isfinite(maxX) ||
        !std::isfinite(maxY) || !std::isfinite(maxZ)) {
        return false;
    }
    if (!(maxX > minX) || !(maxY > minY) || !(maxZ > minZ)) {
        return false;
    }
    out->min = {minX, minY, minZ};
    out->max = {maxX, maxY, maxZ};
    return true;
}

layout::RigidPoseMm suggestPose(const layout::LocalAabbMm& local, double liftZMm) {
    layout::RigidPoseMm pose;
    pose.yawRadians = 0.0;
    // XY：保守放入成形缸；过大则不截断，仅给非负平移起点，交给既有包络闸门失败。
    const double sizeX = local.sizeX();
    const double sizeY = local.sizeY();
    constexpr double kMargin = 10.0;
    double tx = kMargin - local.min.x;
    double ty = kMargin - local.min.y;
    if (sizeX + kMargin <= BuildEnvelopeMm::kWidthX && sizeY + kMargin <= BuildEnvelopeMm::kDepthY) {
        tx = kMargin - local.min.x;
        ty = kMargin - local.min.y;
    }
    pose.translation.x = tx;
    pose.translation.y = ty;

    if (liftZMm > 0.0) {
        // 世界 zmin = local.min.z + tz = liftZMm。
        pose.translation.z = liftZMm - local.min.z;
    } else {
        // 故意不抬离：保持世界 zmin = local.min.z（原点盒则为 0）。
        pose.translation.z = 0.0;
    }
    return pose;
}

} // namespace

std::string openedPartIdForFormat(std::string_view formatTag) {
    const std::string tag = lowerAscii(formatTag);
    if (tag == "iges" || tag == "igs") {
        return "opened-iges";
    }
    return "opened-step";
}

std::optional<OpenedDocumentAabbResult> extractOpenedDocumentAabbMm(const model::DocumentModel& document,
                                                                    std::optional<model::NodeId> nodeId,
                                                                    const std::filesystem::path& sourcePath,
                                                                    std::string_view formatTag,
                                                                    double liftZMm) {
    const double unit = document.lengthUnitToMm();
    Bnd_Box box;
    if (nodeId.has_value() && *nodeId < document.nodeCount()) {
        box = document.node(*nodeId).worldBox;
    } else {
        box = document.worldBox();
    }

    OpenedDocumentAabbResult result;
    if (!boxToLocalAabbMm(box, unit, &result.localBoxMm)) {
        return std::nullopt;
    }
    result.suggestedPose = suggestPose(result.localBoxMm, liftZMm);
    result.partId = openedPartIdForFormat(formatTag);
    result.openFormat = lowerAscii(formatTag);
    if (result.openFormat == "igs") {
        result.openFormat = "iges";
    } else if (result.openFormat == "stp" || result.openFormat == "step") {
        result.openFormat = "step";
    } else if (result.openFormat.empty()) {
        result.openFormat = "step";
        result.partId = "opened-step";
    }
    result.sourcePath = sourcePath;
    result.rotationLimitNote =
        "world-aabb-only;explicit-pose;no-silent-yaw-from-general-assembly-trsf;not-real-mesh-two-pass";
    return result;
}

} // namespace steplens::slm::ui
