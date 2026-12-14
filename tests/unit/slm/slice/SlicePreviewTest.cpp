#include "slm/common/ProcessWindow.h"
#include "slm/common/TaskSession.h"
#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/slice/SlicePreview.h"
#include "slm/slice/SliceTypes.h"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

namespace {

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-slice";
    std::filesystem::create_directories(dir);
    return dir;
}

steplens::slm::layout::WorldAabbMm box(double x0, double y0, double z0, double x1, double y1, double z1) {
    return steplens::slm::layout::WorldAabbMm{{x0, y0, z0}, {x1, y1, z1}};
}

} // namespace

TEST(SlmSlicePreview, DefaultLayerThicknessIsLocked006) {
    steplens::slm::slice::SlicePreview preview;
    EXPECT_DOUBLE_EQ(preview.layerThicknessMm(), steplens::slm::ProcessWindowRecord::layerThicknessMm());
    EXPECT_DOUBLE_EQ(preview.layerThicknessMm(), 0.06);
}

TEST(SlmSlicePreview, LayerOrderAndSectionsAreMeasurable) {
    steplens::slm::slice::SlicePreview preview;
    // 高度 0.30 mm → 5 层 @ 0.06 mm。
    preview.addSolidPrism(box(10.0, 10.0, 0.0, 30.0, 25.0, 0.30));
    preview.rebuildLayers();
    ASSERT_EQ(preview.layerCount(), 5u);
    for (std::size_t i = 0; i < preview.layerCount(); ++i) {
        const auto* layer = preview.layerAt(i);
        ASSERT_NE(layer, nullptr);
        EXPECT_EQ(layer->index, static_cast<int>(i));
        EXPECT_NEAR(layer->zBottomMm, static_cast<double>(i) * 0.06, 1e-12);
        EXPECT_NEAR(layer->zMidMm, layer->zBottomMm + 0.03, 1e-12);
        EXPECT_NEAR(layer->zTopMm, layer->zBottomMm + 0.06, 1e-12);
        ASSERT_FALSE(layer->contours.empty());
        EXPECT_TRUE(layer->contours.front().closed);
        EXPECT_GE(layer->contours.front().points.size(), 4u);
    }
    EXPECT_TRUE(preview.check().mayExport());
}

TEST(SlmSlicePreview, EnvelopeOverflowFailsAndDoesNotExport) {
    const auto dir = tempDir();
    const auto blocked = dir / "slice-xy-overflow.txt";
    steplens::slm::slice::SlicePreview preview;
    preview.addSolidPrism(box(400.0, 10.0, 0.0, 450.0, 40.0, 1.0)); // max.x > 425
    preview.rebuildLayers();
    const auto result = preview.check();
    EXPECT_EQ(result.status, steplens::slm::slice::SliceCheckStatus::EnvelopeFailed);
    EXPECT_FALSE(result.mayExport());

    auto session = steplens::slm::TaskSession::openOriginal(
        [&] {
            const auto original = dir / "slice-xy-original.step";
            std::ofstream out(original, std::ios::binary | std::ios::trunc);
            out << "SLICE-XY";
            return original;
        }(),
        "step");
    ASSERT_TRUE(session.has_value());
    const auto saved = preview.saveCheckedPreviewAs(*session, blocked);
    EXPECT_NE(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked));
}

TEST(SlmSlicePreview, RejectsZEqual420AndAbove) {
    // 包络失败在切片层生成前即可判定，避免为顶满高度生成数千层。
    steplens::slm::slice::SlicePreview topFull;
    topFull.addSolidPrism(box(10.0, 10.0, 0.0, 20.0, 20.0, 420.0));
    auto result = topFull.check();
    EXPECT_EQ(result.status, steplens::slm::slice::SliceCheckStatus::EnvelopeFailed);
    EXPECT_EQ(result.envelopeVerdict, steplens::slm::EnvelopeVerdict::RejectZTopFull);
    EXPECT_FALSE(result.mayExport());

    steplens::slm::slice::SlicePreview over;
    over.addSolidPrism(box(10.0, 10.0, 0.0, 20.0, 20.0, 420.1));
    result = over.check();
    EXPECT_EQ(result.status, steplens::slm::slice::SliceCheckStatus::EnvelopeFailed);
    EXPECT_EQ(result.envelopeVerdict, steplens::slm::EnvelopeVerdict::RejectExceedsZ);
    EXPECT_FALSE(result.mayExport());

    steplens::slm::slice::SlicePreview oneMeter;
    oneMeter.addSolidPrism(
        box(10.0, 10.0, 0.0, 20.0, 20.0, steplens::slm::BuildEnvelopeMm::kForbiddenOneMeter));
    result = oneMeter.check();
    EXPECT_EQ(result.status, steplens::slm::slice::SliceCheckStatus::EnvelopeFailed);
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmSlicePreview, EmptyLayerFailsAndDoesNotExport) {
    const auto dir = tempDir();
    const auto blocked = dir / "slice-empty-layer.txt";
    steplens::slm::slice::SlicePreview preview;
    // 两段实心，中间 Z 向间隙 → 层中面落入间隙则为空层。
    preview.addSolidPrism(box(10.0, 10.0, 0.00, 30.0, 25.0, 0.12));
    preview.addSolidPrism(box(10.0, 10.0, 0.30, 30.0, 25.0, 0.42));
    preview.rebuildLayers();
    ASSERT_GT(preview.layerCount(), 0u);
    bool sawEmpty = false;
    for (const auto& layer : preview.layers()) {
        if (layer.empty()) {
            sawEmpty = true;
            break;
        }
    }
    ASSERT_TRUE(sawEmpty);
    const auto result = preview.check();
    EXPECT_EQ(result.status, steplens::slm::slice::SliceCheckStatus::EmptyLayer);
    EXPECT_FALSE(result.mayExport());

    const auto original = dir / "slice-empty-original.step";
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "SLICE-EMPTY";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto saved = preview.saveCheckedPreviewAs(*session, blocked);
    EXPECT_NE(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked));
}

TEST(SlmSlicePreview, ObviousDisconnectionFailsAndDoesNotExport) {
    const auto dir = tempDir();
    const auto blocked = dir / "slice-broken.txt";
    steplens::slm::slice::SlicePreview preview;
    preview.addSolidPrism(box(10.0, 10.0, 0.0, 30.0, 25.0, 0.18));
    preview.setForceBrokenContourOnLayer(1);
    preview.rebuildLayers();
    const auto result = preview.check();
    EXPECT_EQ(result.status, steplens::slm::slice::SliceCheckStatus::Disconnection);
    EXPECT_FALSE(result.mayExport());

    const auto original = dir / "slice-broken-original.step";
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "SLICE-BROKEN";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto saved = preview.saveCheckedPreviewAs(*session, blocked);
    EXPECT_NE(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked));
}

TEST(SlmSlicePreview, SaveKeepsOriginalChecksumAndRejectsOverwrite) {
    const auto dir = tempDir();
    const auto original = dir / "customer-part.step";
    const auto outPath = dir / "slice-preview-record.txt";
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "SLICE-ORIGINAL-V1";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto checksum = session->original().checksum;

    steplens::slm::slice::SlicePreview preview;
    preview.addSolidPrism(box(5.0, 5.0, 0.0, 25.0, 20.0, 0.24));
    preview.rebuildLayers();
    ASSERT_TRUE(preview.check().mayExport());

    const auto rejected = preview.saveCheckedPreviewAs(*session, original);
    EXPECT_EQ(rejected.reason, steplens::slm::SaveRejectReason::TargetIsOriginalPath);

    const auto saved = preview.saveCheckedPreviewAs(*session, outPath);
    EXPECT_EQ(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(outPath));
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksum);
    {
        std::ifstream in(original, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(body, "SLICE-ORIGINAL-V1");
    }
}

TEST(SlmSlicePreview, SerializationMarksUnverifiedNonMachineReady) {
    steplens::slm::slice::SlicePreview preview;
    preview.addSolidPrism(box(5.0, 5.0, 0.0, 15.0, 15.0, 0.12));
    preview.rebuildLayers();
    ASSERT_TRUE(preview.check().mayExport());
    const auto bytes = preview.serializePreviewRecord();
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_NE(text.find("unverified"), std::string::npos);
    EXPECT_NE(text.find("not-machine-ready-slice"), std::string::npos);
    EXPECT_NE(text.find("not-CLI"), std::string::npos);
    EXPECT_NE(text.find("not-SLC"), std::string::npos);
    EXPECT_NE(text.find("not-MakeStar-executable"), std::string::npos);
    EXPECT_NE(text.find("layer_thickness_mm=0.06"), std::string::npos);
    EXPECT_NE(text.find("layer_merge=none"), std::string::npos);
    EXPECT_NE(text.find("成形缸"), std::string::npos);
    EXPECT_NE(text.find("425x425x420"), std::string::npos);
}
