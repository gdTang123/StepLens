#pragma once

#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/support/SupportTypes.h"

#include <TopoDS_Shape.hxx>

#include <cstdint>
#include <string>
#include <vector>

namespace steplens::slm::support {

enum class SupportCheckStatus : std::uint8_t {
    Pass = 0,
    EnvelopeFailed = 1,
    InterferenceFailed = 2,
    EmptyActiveSet = 3,
    WrongDevice = 4,
    MissingPart = 5,
    FootprintFailed = 6,
    NonPlanarBottom = 7,
};

struct SupportCheckResult {
    SupportCheckStatus status = SupportCheckStatus::EmptyActiveSet;
    EnvelopeVerdict envelopeVerdict = EnvelopeVerdict::Accept;
    std::string message;

    // 检查失败时不得进入导出。
    [[nodiscard]] bool mayExport() const noexcept {
        return status == SupportCheckStatus::Pass;
    }
};

// 附着带以上：柱身实体（限顶面附着带之下）与补偿实体做布尔交，交集体积绝对值大于阈则判穿入。
// 不得只靠有限截面/高度采样点。合法底面附着（顶贴 zmin）短路返回不穿入。
// 布尔未完成、交集句柄无效、柱身盒/实体构造失败等无法得出可靠体积时，返回穿入（不得放行）。
// 布尔成功且无体积交（含面接触体积 0）仍为不穿入。供 SupportCheck 与 TaskPack 共用。
[[nodiscard]] bool supportPenetratesSolidAboveAttachmentBand(const SupportDefinition& support,
                                                             const TopoDS_Shape& solid, double footprintZmin);

// 对未抑制支撑做成形缸包络与零件干涉校核。不含全自动重生成。
// footprintShape 非空时：贴近全局 zmin 的支撑顶面 XY 须落在近底水平轮廓内（方案 S；不得靠世界 AABB
// 底面矩形过闸）。meshDriven=true（方案 Q 补偿网格或方案 R 第一遍摆放形体网格）：额外校核顶面到
// 实体表面贴合；顶面贴合更高悬垂下表面时不得仅因未贴近全局 zmin 被拒，也不得仅因与世界 AABB
// 体积交叉误杀空腔柱；须以柱身与实体的交集体积闭门明显穿入。近底截面无法构造轮廓时，meshDriven
// 不得再因此返回 NonPlanarBottom 误停；包络/明显干涉闸不得关闭。
[[nodiscard]] SupportCheckResult checkSupports(const std::string& deviceId, const layout::PlacedPart& part,
                                               const std::vector<SupportDefinition>& supports,
                                               const TopoDS_Shape* footprintShapeMm = nullptr,
                                               bool meshDriven = false);

// StepLens-1205-108 临时诊断：与网格驱动贴合闸同一套顶面 5 点 DistShapeShape，打印采样点/最近点/dz/水平距；
// 不改变判定。读完 CI 后删除。
void dumpSupportNearestPointDiag(const char* tag, const TopoDS_Shape& solid,
                                 const std::vector<SupportDefinition>& supports);
} // namespace steplens::slm::support
