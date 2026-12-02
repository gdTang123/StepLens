#include "slm/layout/LayoutCheck.h"

#include "slm/common/ProcessWindow.h"

namespace steplens::slm::layout {
namespace {

LayoutCheckResult failEnvelope(EnvelopeVerdict verdict, const char* message) {
    LayoutCheckResult result;
    result.status = LayoutCheckStatus::EnvelopeFailed;
    result.envelopeVerdict = verdict;
    result.message = message;
    return result;
}

} // namespace

bool aabbsCollide(const WorldAabbMm& a, const WorldAabbMm& b) {
    return a.min.x < b.max.x && a.max.x > b.min.x && a.min.y < b.max.y && a.max.y > b.min.y &&
           a.min.z < b.max.z && a.max.z > b.min.z;
}

LayoutCheckResult checkLayout(const std::string& deviceId, const std::vector<PlacedPart>& parts) {
    LayoutCheckResult result;
    if (deviceId != ProcessWindowRecord::device()) {
        result.status = LayoutCheckStatus::WrongDevice;
        result.message = "设备标识必须是 FS421M";
        return result;
    }
    if (parts.empty()) {
        result.status = LayoutCheckStatus::EmptyPlan;
        result.message = "排版计划为空";
        return result;
    }

    std::vector<WorldAabbMm> worlds;
    worlds.reserve(parts.size());
    for (const PlacedPart& part : parts) {
        const WorldAabbMm world = worldAabbFromLocalYaw(part.localBox, part.pose);
        const EnvelopeVerdict extents =
            checkConservativeAabbExtentsMm(world.sizeX(), world.sizeY(), world.sizeZ());
        if (extents != EnvelopeVerdict::Accept) {
            return failEnvelope(extents, "零件包围盒尺寸未通过保守包络规则（含 Z 不顶满 / 拒绝 1 m）");
        }
        if (world.min.x < 0.0 || world.min.y < 0.0 || world.min.z < 0.0 ||
            world.max.x > BuildEnvelopeMm::kWidthX || world.max.y > BuildEnvelopeMm::kDepthY) {
            return failEnvelope(EnvelopeVerdict::RejectExceedsXY, "放置后世界包围盒超出成形缸 XY 范围");
        }
        // 确认含基板前：不得顶满 Z=420（含贴顶）。
        if (world.max.z > BuildEnvelopeMm::kHeightZ) {
            return failEnvelope(EnvelopeVerdict::RejectExceedsZ, "放置后世界包围盒 Z 超过 420 mm");
        }
        if (world.max.z == BuildEnvelopeMm::kHeightZ) {
            return failEnvelope(EnvelopeVerdict::RejectZTopFull, "放置后世界包围盒顶满 Z=420 mm");
        }
        worlds.push_back(world);
    }

    for (std::size_t i = 0; i < worlds.size(); ++i) {
        for (std::size_t j = i + 1; j < worlds.size(); ++j) {
            if (aabbsCollide(worlds[i], worlds[j])) {
                result.status = LayoutCheckStatus::CollisionFailed;
                result.message = "零件包围盒相交，碰撞检查失败";
                return result;
            }
        }
    }

    result.status = LayoutCheckStatus::Pass;
    result.message = "包络与碰撞检查通过（人工放置校核，非自动密排）";
    return result;
}

} // namespace steplens::slm::layout
