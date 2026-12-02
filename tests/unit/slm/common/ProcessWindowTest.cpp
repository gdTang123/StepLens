#include "slm/common/ProcessWindow.h"

#include <gtest/gtest.h>

TEST(SlmProcessWindow, LockedLayerThicknessMaterialAndDevice) {
    EXPECT_DOUBLE_EQ(steplens::slm::ProcessWindowRecord::layerThicknessMm(), 0.06);
    EXPECT_STREQ(steplens::slm::ProcessWindowRecord::material(), "TC4");
    EXPECT_STREQ(steplens::slm::ProcessWindowRecord::device(), "FS421M");

    steplens::slm::ProcessWindowRecord record;
    EXPECT_EQ(record.scanStrategyStatus(), steplens::slm::ProcessFieldStatus::Unwritten);
    EXPECT_EQ(record.heatTreatmentStatus(), steplens::slm::ProcessFieldStatus::Unwritten);
}

TEST(SlmProcessWindow, RejectsInventedScanAndHeatTreatment) {
    steplens::slm::ProcessWindowRecord record;
    EXPECT_FALSE(record.tryWriteInventedScanStrategy("made-up-hatch-120W"));
    EXPECT_EQ(record.scanStrategyStatus(), steplens::slm::ProcessFieldStatus::Unwritten);

    EXPECT_FALSE(record.tryWriteInventedHeatTreatment(true));
    EXPECT_FALSE(record.tryWriteInventedHeatTreatment(false));
    EXPECT_EQ(record.heatTreatmentStatus(), steplens::slm::ProcessFieldStatus::Unwritten);

    EXPECT_TRUE(record.markScanStrategyAwaitingWrittenParams());
    EXPECT_EQ(record.scanStrategyStatus(), steplens::slm::ProcessFieldStatus::AwaitingSiteOrFarsoonWritten);
    EXPECT_TRUE(record.markHeatTreatmentAwaitingWrittenParams());
    EXPECT_EQ(record.heatTreatmentStatus(), steplens::slm::ProcessFieldStatus::AwaitingSiteOrFarsoonWritten);

    // 即使已标记待书面写入，仍拒绝自编值。
    EXPECT_FALSE(record.tryWriteInventedScanStrategy("still-invented"));
    EXPECT_FALSE(record.tryWriteInventedHeatTreatment(true));
}
