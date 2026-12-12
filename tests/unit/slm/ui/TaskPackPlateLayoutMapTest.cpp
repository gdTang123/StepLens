#include "slm/ui/TaskPackPlateLayoutMap.h"

#include <gtest/gtest.h>

TEST(TaskPackPlateLayoutMap, EnvelopeUsesLocked425Square) {
    EXPECT_DOUBLE_EQ(steplens::slm::ui::plateLayoutEnvelopeWidthMm(), 425.0);
    EXPECT_DOUBLE_EQ(steplens::slm::ui::plateLayoutEnvelopeDepthMm(), 425.0);
}

TEST(TaskPackPlateLayoutMap, SameScaleForXAndYAndSquareFrame) {
    const auto t = steplens::slm::ui::computePlateLayoutViewTransform(800, 500, 28);
    EXPECT_GT(t.scaleMmToPx, 0.0);
    EXPECT_DOUBLE_EQ(t.frameSizePx, 425.0 * t.scaleMmToPx);

    const auto origin = t.mapPlateXy(0.0, 0.0);
    const auto xAxis = t.mapPlateXy(425.0, 0.0);
    const auto yAxis = t.mapPlateXy(0.0, 425.0);
    EXPECT_NEAR(xAxis.x - origin.x, 425.0 * t.scaleMmToPx, 1e-9);
    EXPECT_NEAR(origin.y - yAxis.y, 425.0 * t.scaleMmToPx, 1e-9);
    // 不得把 X、Y 分别拉伸到铺满画布：两侧增量相等（同一比例）。
    EXPECT_NEAR(xAxis.x - origin.x, origin.y - yAxis.y, 1e-9);
}

TEST(TaskPackPlateLayoutMap, OverflowKeepsEnvelopeScale) {
    const int margin = 28;
    const auto t = steplens::slm::ui::computePlateLayoutViewTransform(400, 400, margin);
    const auto inside = t.mapPlateXy(10.0, 10.0);
    const auto outside = t.mapPlateXy(-20.0, 450.0);
    // 越界点仍按同一比例；落在外框边距方向上，不得改外框尺寸映射。
    EXPECT_NEAR(outside.x - inside.x, (-20.0 - 10.0) * t.scaleMmToPx, 1e-9);
    EXPECT_NEAR(outside.y - inside.y, -((450.0 - 10.0) * t.scaleMmToPx), 1e-9);
    EXPECT_LT(outside.x, t.frameLeftPx);
    EXPECT_LT(outside.y, t.frameTopPx);
    EXPECT_GE(outside.x, 0.0); // 仍可落在固定边距内被看见
}

TEST(TaskPackPlateLayoutMap, NonSquareCanvasLetterboxesEnvelope) {
    const auto t = steplens::slm::ui::computePlateLayoutViewTransform(900, 300, 20);
    // 画布非正方形时按外框等比放入并留边；边长由较短内边决定，外框仍为正方形。
    EXPECT_NEAR(t.frameSizePx, 300.0 - 40.0, 1e-9);
    EXPECT_LT(t.frameSizePx + 1.0, 900.0 - 40.0);
    EXPECT_DOUBLE_EQ(t.scaleMmToPx * 425.0, t.frameSizePx);
}
