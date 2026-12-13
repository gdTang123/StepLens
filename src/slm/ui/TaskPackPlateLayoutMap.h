#pragma once

#include "slm/geom/BuildEnvelope.h"

namespace steplens::slm::ui {

// 成形缸俯视映射（方案 X）：外框固定 [0, kWidthX]×[0, kDepthY]，X/Y 同一毫米到像素比例，
// 外框在画面上保持正方形；不按角色包围盒各自缩放或居中。
struct PlateLayoutPixelPoint {
    double x = 0.0;
    double y = 0.0;
};

struct PlateLayoutViewTransform {
    double scaleMmToPx = 1.0;
    double frameLeftPx = 0.0; // 板系 (0, *) 的屏幕 X
    double frameTopPx = 0.0;  // 板系 (*, kDepthY) 的屏幕 Y（外框顶边）
    double frameSizePx = 0.0; // 外框边长（像素），正方形

    // 板系 Y 向上 → 屏幕 Y 向下。越界点仍按同一比例映射（可落入固定边距内）。
    [[nodiscard]] PlateLayoutPixelPoint mapPlateXy(double xMm, double yMm) const noexcept;
};

// marginPx：外框四周固定边距，用于看到越出 [0,425]×[0,425] 的网格；不得用网格范围改外框比例。
[[nodiscard]] PlateLayoutViewTransform computePlateLayoutViewTransform(int canvasWidthPx, int canvasHeightPx,
                                                                       int marginPx) noexcept;

[[nodiscard]] constexpr double plateLayoutEnvelopeWidthMm() noexcept {
    return BuildEnvelopeMm::kWidthX;
}

[[nodiscard]] constexpr double plateLayoutEnvelopeDepthMm() noexcept {
    return BuildEnvelopeMm::kDepthY;
}

} // namespace steplens::slm::ui
