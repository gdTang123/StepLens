#pragma once

#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/support/SupportTypes.h"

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

// 对未抑制支撑做成形缸包络与零件干涉校核。不含全自动重生成。
[[nodiscard]] SupportCheckResult checkSupports(const std::string& deviceId, const layout::PlacedPart& part,
                                               const std::vector<SupportDefinition>& supports);

} // namespace steplens::slm::support
