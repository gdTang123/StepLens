#pragma once

#include <cstdint>

namespace steplens::slm {

// FS421M 公开成形缸尺寸（毫米）。有效高度是否含基板仍待确认；确认前不得顶满 420。
struct BuildEnvelopeMm {
    static constexpr double kWidthX = 425.0;
    static constexpr double kDepthY = 425.0;
    static constexpr double kHeightZ = 420.0;
    // 1 m 不得用于排版或试样设计。
    static constexpr double kForbiddenOneMeter = 1000.0;
};

enum class EnvelopeVerdict : std::uint8_t {
    Accept = 0,
    RejectNonPositive = 1,
    RejectExceedsXY = 2,
    RejectExceedsZ = 3,
    RejectZTopFull = 4,
};

// 保守包络规则（单位毫米）：
// - sizeX/sizeY 须 >0 且 <= 425；
// - sizeZ 须 >0；
// - sizeZ > 420 拒绝（含 1 m）；
// - sizeZ == 420 视为顶满而拒绝（为含基板争议预留余量，不发明具体余量毫米数）；
// - 0 < sizeZ < 420 且 XY 合格则接受。
// 本接口只做包围盒尺寸判定，不含排版算法。
[[nodiscard]] EnvelopeVerdict checkConservativeAabbExtentsMm(double sizeX, double sizeY, double sizeZ);

} // namespace steplens::slm
