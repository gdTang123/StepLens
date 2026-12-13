#include "slm/ui/TaskPackPlateLayoutMap.h"

#include <algorithm>
#include <cmath>

namespace steplens::slm::ui {

PlateLayoutPixelPoint PlateLayoutViewTransform::mapPlateXy(double xMm, double yMm) const noexcept {
    PlateLayoutPixelPoint out;
    out.x = frameLeftPx + xMm * scaleMmToPx;
    // 板系原点在外框左下；外框顶边对应 y = kDepthY。
    out.y = frameTopPx + frameSizePx - yMm * scaleMmToPx;
    return out;
}

PlateLayoutViewTransform computePlateLayoutViewTransform(int canvasWidthPx, int canvasHeightPx,
                                                         int marginPx) noexcept {
    PlateLayoutViewTransform t;
    const double envW = plateLayoutEnvelopeWidthMm();
    const double envD = plateLayoutEnvelopeDepthMm();
    // 签署澄清：X、Y 同一比例；外框正方形。两轴公开尺寸相等；若将来不等仍取 min 保持正方形映射边。
    const double envSide = std::min(envW, envD);

    const int m = std::max(0, marginPx);
    const int innerW = std::max(1, canvasWidthPx - 2 * m);
    const int innerH = std::max(1, canvasHeightPx - 2 * m);
    const double scale =
        std::min(static_cast<double>(innerW) / envSide, static_cast<double>(innerH) / envSide);
    if (!(scale > 0.0) || !std::isfinite(scale)) {
        t.scaleMmToPx = 1.0;
        t.frameLeftPx = static_cast<double>(m);
        t.frameTopPx = static_cast<double>(m);
        t.frameSizePx = envSide;
        return t;
    }

    const double used = envSide * scale;
    t.scaleMmToPx = scale;
    t.frameSizePx = used;
    t.frameLeftPx = static_cast<double>(m) + (static_cast<double>(innerW) - used) * 0.5;
    t.frameTopPx = static_cast<double>(m) + (static_cast<double>(innerH) - used) * 0.5;
    return t;
}

} // namespace steplens::slm::ui
