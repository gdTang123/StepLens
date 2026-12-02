#pragma once

#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace steplens::slm::layout {

enum class LayoutCheckStatus : std::uint8_t {
    Pass = 0,
    EnvelopeFailed = 1,
    CollisionFailed = 2,
    EmptyPlan = 3,
    WrongDevice = 4,
};

struct LayoutCheckResult {
    LayoutCheckStatus status = LayoutCheckStatus::EmptyPlan;
    EnvelopeVerdict envelopeVerdict = EnvelopeVerdict::Accept;
    std::string message;
    // 检查失败时不得进入导出。
    [[nodiscard]] bool mayExport() const noexcept {
        return status == LayoutCheckStatus::Pass;
    }
};

// 人工放置后的排版校核：包络（含不顶满）+ 零件间 AABB 碰撞。不含自动密排。
[[nodiscard]] LayoutCheckResult checkLayout(const std::string& deviceId,
                                            const std::vector<PlacedPart>& parts);

[[nodiscard]] bool aabbsCollide(const WorldAabbMm& a, const WorldAabbMm& b);

} // namespace steplens::slm::layout
