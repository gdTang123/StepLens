#include "slm/common/TaskSession.h"
#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutCheck.h"
#include "slm/layout/LayoutPlan.h"
#include "slm/layout/LayoutTypes.h"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

namespace {

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-layout";
    std::filesystem::create_directories(dir);
    return dir;
}

steplens::slm::layout::PlacedPart boxPart(const std::string& id, double sx, double sy, double sz, double tx,
                                          double ty, double tz, double yaw = 0.0) {
    steplens::slm::layout::PlacedPart part;
    part.id = id;
    part.localBox = steplens::slm::layout::makeBoxFromOrigin(sx, sy, sz);
    part.pose.translation = {tx, ty, tz};
    part.pose.yawRadians = yaw;
    return part;
}

} // namespace

TEST(SlmLayoutPlan, AcceptsPlacementInsideEnvelopeBelow420) {
    steplens::slm::layout::LayoutPlan plan;
    plan.placePart(boxPart("a", 50.0, 40.0, 30.0, 10.0, 20.0, 5.0));
    const auto result = plan.check();
    EXPECT_EQ(result.status, steplens::slm::layout::LayoutCheckStatus::Pass);
    EXPECT_TRUE(result.mayExport());
}

TEST(SlmLayoutPlan, RejectsExtentZEqual420) {
    steplens::slm::layout::LayoutPlan plan;
    plan.placePart(boxPart("tall", 10.0, 10.0, 420.0, 0.0, 0.0, 0.0));
    const auto result = plan.check();
    EXPECT_EQ(result.status, steplens::slm::layout::LayoutCheckStatus::EnvelopeFailed);
    EXPECT_EQ(result.envelopeVerdict, steplens::slm::EnvelopeVerdict::RejectZTopFull);
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmLayoutPlan, RejectsExtentAbove420IncludingOneMeter) {
    steplens::slm::layout::LayoutPlan over;
    over.placePart(boxPart("over", 10.0, 10.0, 420.1, 0.0, 0.0, 0.0));
    auto result = over.check();
    EXPECT_EQ(result.status, steplens::slm::layout::LayoutCheckStatus::EnvelopeFailed);
    EXPECT_EQ(result.envelopeVerdict, steplens::slm::EnvelopeVerdict::RejectExceedsZ);
    EXPECT_FALSE(result.mayExport());

    steplens::slm::layout::LayoutPlan oneMeter;
    oneMeter.placePart(
        boxPart("m", 10.0, 10.0, steplens::slm::BuildEnvelopeMm::kForbiddenOneMeter, 0.0, 0.0, 0.0));
    result = oneMeter.check();
    EXPECT_EQ(result.status, steplens::slm::layout::LayoutCheckStatus::EnvelopeFailed);
    EXPECT_EQ(result.envelopeVerdict, steplens::slm::EnvelopeVerdict::RejectExceedsZ);
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmLayoutPlan, RejectsPlacementThatTopsOutAt420) {
    steplens::slm::layout::LayoutPlan plan;
    // 高度 100，底面 z=320 → 顶面 z=420，视为顶满拒绝。
    plan.placePart(boxPart("top", 10.0, 10.0, 100.0, 0.0, 0.0, 320.0));
    const auto result = plan.check();
    EXPECT_EQ(result.status, steplens::slm::layout::LayoutCheckStatus::EnvelopeFailed);
    EXPECT_EQ(result.envelopeVerdict, steplens::slm::EnvelopeVerdict::RejectZTopFull);
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmLayoutPlan, CollisionFailsWhenBoxesOverlapAndPassesWhenSeparated) {
    steplens::slm::layout::LayoutPlan collide;
    collide.placePart(boxPart("a", 20.0, 20.0, 20.0, 0.0, 0.0, 0.0));
    collide.placePart(boxPart("b", 20.0, 20.0, 20.0, 10.0, 0.0, 0.0));
    auto result = collide.check();
    EXPECT_EQ(result.status, steplens::slm::layout::LayoutCheckStatus::CollisionFailed);
    EXPECT_FALSE(result.mayExport());

    steplens::slm::layout::LayoutPlan clear;
    clear.placePart(boxPart("a", 20.0, 20.0, 20.0, 0.0, 0.0, 0.0));
    clear.placePart(boxPart("b", 20.0, 20.0, 20.0, 30.0, 0.0, 0.0));
    result = clear.check();
    EXPECT_EQ(result.status, steplens::slm::layout::LayoutCheckStatus::Pass);
    EXPECT_TRUE(result.mayExport());
}

TEST(SlmLayoutPlan, SaveDoesNotOverwriteOriginalChecksum) {
    const auto dir = tempDir();
    const auto original = dir / "customer-part.step";
    const auto layoutOut = dir / "layout-result.txt";
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "LAYOUT-ORIGINAL-V1";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto checksum = session->original().checksum;

    steplens::slm::layout::LayoutPlan plan;
    plan.placePart(boxPart("a", 15.0, 15.0, 15.0, 5.0, 5.0, 5.0));
    ASSERT_TRUE(plan.check().mayExport());

    const auto rejected = plan.saveCheckedResultAs(*session, original);
    EXPECT_EQ(rejected.reason, steplens::slm::SaveRejectReason::TargetIsOriginalPath);

    const auto saved = plan.saveCheckedResultAs(*session, layoutOut);
    EXPECT_EQ(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(layoutOut));
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksum);
    {
        std::ifstream in(original, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(body, "LAYOUT-ORIGINAL-V1");
    }

    steplens::slm::layout::LayoutPlan bad;
    bad.placePart(boxPart("bad", 10.0, 10.0, 1000.0, 0.0, 0.0, 0.0));
    const auto blocked = bad.saveCheckedResultAs(*session, dir / "should-not-write.txt");
    EXPECT_NE(blocked.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(dir / "should-not-write.txt"));
}
