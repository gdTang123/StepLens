#pragma once

#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace steplens::slm::export_ {

enum class TaskPackRole : std::uint8_t {
    PartCompensated = 0,
    Support = 1,
    Compensation = 2,
};

[[nodiscard]] inline const char* roleFileStem(TaskPackRole role) noexcept {
    switch (role) {
    case TaskPackRole::PartCompensated:
        return "part-compensated";
    case TaskPackRole::Support:
        return "support";
    case TaskPackRole::Compensation:
        return "compensation";
    }
    const TaskPackRole exhausted = role;
    (void)exhausted;
    return "unknown";
}

// 角色网格：默认由 AABB 合成盒体写出；亦可挂已生成的 ASCII STL 字节（补偿体等）。
// box 始终是成形板系下的包络/干涉检查包围盒（与 STL 顶点坐标系可以不同：
// compensation.stl 可在变形局部系，但其 box 必须是变到成形板系后的 AABB）。
// 第一期不冒称真实 STEP。
struct RoleMeshBox {
    TaskPackRole role = TaskPackRole::PartCompensated;
    layout::WorldAabbMm box;
    std::vector<std::uint8_t> stlBytes; // 非空则写出该网格，不再 writeAsciiBoxStl
    bool present = false;

    [[nodiscard]] bool hasCustomStl() const noexcept {
        return !stlBytes.empty();
    }
};

enum class TaskPackCheckStatus : std::uint8_t {
    Pass = 0,
    MissingRole = 1,
    EnvelopeFailed = 2,
    InterferenceFailed = 3,
    EmptyPack = 4,
};

struct TaskPackCheckResult {
    TaskPackCheckStatus status = TaskPackCheckStatus::EmptyPack;
    EnvelopeVerdict envelopeVerdict = EnvelopeVerdict::Accept;
    std::string message;

    [[nodiscard]] bool mayExport() const noexcept {
        return status == TaskPackCheckStatus::Pass;
    }
};

} // namespace steplens::slm::export_
