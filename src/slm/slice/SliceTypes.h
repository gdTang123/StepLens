#pragma once

#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace steplens::slm::slice {

struct Vec2Mm {
    double x = 0.0;
    double y = 0.0;
};

// 截面轮廓：闭合多边形或断裂线段。第一期合成几何，不冒称真实 STEP。
struct SliceContour {
    std::vector<Vec2Mm> points;
    bool closed = true;
};

struct SliceLayer {
    int index = 0;
    double zBottomMm = 0.0;
    double zMidMm = 0.0;
    double zTopMm = 0.0;
    std::vector<SliceContour> contours;

    [[nodiscard]] bool empty() const noexcept {
        return contours.empty();
    }
};

enum class SliceCheckStatus : std::uint8_t {
    Pass = 0,
    EnvelopeFailed = 1,
    EmptyLayer = 2,
    Disconnection = 3,
    EmptyPlan = 4,
    WrongDevice = 5,
};

struct SliceCheckResult {
    SliceCheckStatus status = SliceCheckStatus::EmptyPlan;
    EnvelopeVerdict envelopeVerdict = EnvelopeVerdict::Accept;
    std::string message;

    [[nodiscard]] bool mayExport() const noexcept {
        return status == SliceCheckStatus::Pass;
    }
};

// 合成实心棱柱夹具（世界坐标包围盒）。
struct SolidPrismMm {
    layout::WorldAabbMm box;
};

} // namespace steplens::slm::slice
