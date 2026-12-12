#include "slm/ui/OpenedSlicePreviewRecord.h"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

namespace {

std::string samplePreviewText() {
    return "steplens-slm-slice-v1\n"
           "status=unverified;not-machine-ready-slice;not-CLI;not-SLC;not-MakeStar-executable;"
           "not-real-mesh-two-pass;not-LOCK-ARCH-1-or-3-unconditional-close\n"
           "source=compensation-solid-horizontal-section;slice-compensation-solid\n"
           "support_prisms=1;support-horizontal-section-from-local-yaw-prism;roles-separate;"
           "not-boolean-merged-part\n"
           "preview=internal-slice-preview;not-machine-ready-slice;not-calibrated;not-CLI;not-SLC;"
           "not-MakeStar-executable\n"
           "device=FS421M\n"
           "material=TC4\n"
           "layer_thickness_mm=0.06\n"
           "layer_merge=none;note=no-compute-layer-merge;not-device-print-layer\n"
           "envelope=成形缸-FS421M-425x425x420mm\n"
           "layer_count=2\n"
           "layer index=0 z_bottom=0 z_mid=0.03 z_top=0.06 contours=2 empty=0\n"
           "  contour role=part closed=1 points=5 (1,2) (3,2) (3,4) (1,4) (1,2)\n"
           "  contour role=support closed=1 points=5 (0,0) (0.5,0) (0.5,1) (0,1) (0,0)\n"
           "layer index=1 z_bottom=0.06 z_mid=0.09 z_top=0.12 contours=1 empty=0\n"
           "  contour role=part closed=1 points=4 (2,2) (4,2) (4,5) (2,2)\n";
}

} // namespace

TEST(OpenedSlicePreviewRecord, ParseKeepsPartAndSupportSeparateAndPointsLiteral) {
    const auto record = steplens::slm::ui::OpenedSlicePreviewRecord::parseText(samplePreviewText());
    ASSERT_TRUE(record.has_value());
    ASSERT_EQ(record->layerCount(), 2u);

    const auto* layer0 = record->layerAt(0);
    ASSERT_NE(layer0, nullptr);
    ASSERT_EQ(layer0->contours.size(), 2u);
    EXPECT_EQ(layer0->contours[0].role, steplens::slm::ui::OpenedSlicePreviewContourRole::Part);
    ASSERT_EQ(layer0->contours[0].points.size(), 5u);
    EXPECT_DOUBLE_EQ(layer0->contours[0].points[0].x, 1.0);
    EXPECT_DOUBLE_EQ(layer0->contours[0].points[0].y, 2.0);
    EXPECT_EQ(layer0->contours[1].role, steplens::slm::ui::OpenedSlicePreviewContourRole::Support);

    const auto* layer1 = record->layerAt(1);
    ASSERT_NE(layer1, nullptr);
    ASSERT_EQ(layer1->contours.size(), 1u);
    EXPECT_EQ(layer1->contours[0].role, steplens::slm::ui::OpenedSlicePreviewContourRole::Part);
    // 没有未抑制支撑时不凭空出现 support。
    for (const auto& c : layer1->contours) {
        EXPECT_NE(c.role, steplens::slm::ui::OpenedSlicePreviewContourRole::Support);
    }
}

TEST(OpenedSlicePreviewRecord, LoadFromTaskPackDirectoryReadsSavedFile) {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-opened-slice-preview-record-test";
    std::filesystem::create_directories(dir);
    const auto path = dir / "slice-preview-opened-brep.txt";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << samplePreviewText();
    }
    const auto record = steplens::slm::ui::OpenedSlicePreviewRecord::loadFromTaskPackDirectory(dir);
    ASSERT_TRUE(record.has_value());
    EXPECT_TRUE(record->loadedFromSavedFile());
    EXPECT_EQ(record->sourceTaskPackDirectory(), dir);
    EXPECT_EQ(record->layerCount(), 2u);
}

TEST(OpenedSlicePreviewRecord, NoSupportRoleMeansNoInventedSupportContours) {
    const std::string text = "steplens-slm-slice-v1\n"
                             "support_prisms=0;no-unsuppressed-second-pass-support-contours\n"
                             "layer_count=1\n"
                             "layer index=0 z_bottom=0 z_mid=0.03 z_top=0.06 contours=1 empty=0\n"
                             "  contour role=part closed=1 points=3 (0,0) (1,0) (0,0)\n";
    const auto record = steplens::slm::ui::OpenedSlicePreviewRecord::parseText(text);
    ASSERT_TRUE(record.has_value());
    const auto* layer = record->layerAt(0);
    ASSERT_NE(layer, nullptr);
    ASSERT_EQ(layer->contours.size(), 1u);
    EXPECT_EQ(layer->contours[0].role, steplens::slm::ui::OpenedSlicePreviewContourRole::Part);
}
