#include "slm/support/SupportCheck.h"

#include "slm/common/ProcessWindow.h"
#include "slm/layout/LayoutCheck.h"

#include <cmath>

namespace steplens::slm::support {
namespace {

SupportCheckResult failEnvelope(EnvelopeVerdict verdict, const char* message) {
    SupportCheckResult result;
    result.status = SupportCheckStatus::EnvelopeFailed;
    result.envelopeVerdict = verdict;
    result.message = message;
    return result;
}

bool xyOverlap(const layout::WorldAabbMm& a, const layout::WorldAabbMm& b) {
    return a.min.x < b.max.x && a.max.x > b.min.x && a.min.y < b.max.y && a.max.y > b.min.y;
}

// 支撑与零件：允许附着带内接触；Z 向明显穿入或整体 AABB 深交叉则失败。
bool clearInterferenceBeyondAttachment(const layout::WorldAabbMm& support, const layout::WorldAabbMm& part) {
    if (!layout::aabbsCollide(support, part)) {
        return false;
    }

    // 合法附着：XY 有重叠，且支撑顶面落在零件底面附近的附着带内。
    const bool contactOnBottom = xyOverlap(support, part) &&
                                 std::abs(support.max.z - part.min.z) <= kAttachmentBandMm + 1e-9 &&
                                 support.min.z < part.min.z + 1e-9;
    if (contactOnBottom) {
        // 支撑体不应明显伸入零件内部（超过附着带）。
        if (support.max.z > part.min.z + kAttachmentBandMm + 1e-9) {
            return true;
        }
        return false;
    }
    return true;
}

} // namespace

SupportCheckResult checkSupports(const std::string& deviceId, const layout::PlacedPart& part,
                                 const std::vector<SupportDefinition>& supports) {
    SupportCheckResult result;
    if (deviceId != ProcessWindowRecord::device()) {
        result.status = SupportCheckStatus::WrongDevice;
        result.message = "设备标识必须是 FS421M";
        return result;
    }
    if (part.id.empty()) {
        result.status = SupportCheckStatus::MissingPart;
        result.message = "缺少已放置零件夹具";
        return result;
    }

    const layout::WorldAabbMm partWorld = layout::worldAabbFromLocalYaw(part.localBox, part.pose);

    std::size_t active = 0;
    for (const SupportDefinition& support : supports) {
        if (support.suppressed) {
            continue;
        }
        ++active;

        const layout::WorldAabbMm world = worldAabbOf(support);
        const EnvelopeVerdict extents =
            checkConservativeAabbExtentsMm(world.sizeX(), world.sizeY(), world.sizeZ());
        if (extents != EnvelopeVerdict::Accept) {
            return failEnvelope(extents, "支撑包围盒尺寸未通过保守包络规则（含 Z 不顶满 / 拒绝 1 m）");
        }
        if (world.min.x < 0.0 || world.min.y < 0.0 || world.min.z < 0.0 ||
            world.max.x > BuildEnvelopeMm::kWidthX || world.max.y > BuildEnvelopeMm::kDepthY) {
            return failEnvelope(EnvelopeVerdict::RejectExceedsXY, "支撑世界包围盒超出成形缸 XY 范围");
        }
        if (world.max.z > BuildEnvelopeMm::kHeightZ) {
            return failEnvelope(EnvelopeVerdict::RejectExceedsZ, "支撑世界包围盒 Z 超过 420 mm");
        }
        if (world.max.z == BuildEnvelopeMm::kHeightZ) {
            return failEnvelope(EnvelopeVerdict::RejectZTopFull, "支撑世界包围盒顶满 Z=420 mm");
        }

        if (clearInterferenceBeyondAttachment(world, partWorld)) {
            result.status = SupportCheckStatus::InterferenceFailed;
            result.message = "支撑与零件围拥盒明显交叉（超出接触/附着带）";
            return result;
        }
    }

    if (active == 0) {
        result.status = SupportCheckStatus::EmptyActiveSet;
        result.message = "无未抑制的支撑可导出";
        return result;
    }

    result.status = SupportCheckStatus::Pass;
    result.message = "支撑包络与干涉检查通过（可编辑规则几何，非全自动重生成，非上机确认）";
    return result;
}

} // namespace steplens::slm::support
