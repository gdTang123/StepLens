#pragma once

#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutTypes.h"

#include <cstdint>
#include <string>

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
    default: {
        const TaskPackRole exhausted = role;
        (void)exhausted;
        return "unknown";
    }
    }
}

// 合成盒体角色网格（世界坐标包围盒）。第一期不冒称真实 STEP。
struct RoleMeshBox {
    TaskPackRole role = TaskPackRole::PartCompensated;
    layout::WorldAabbMm box;
    bool present = false;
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
