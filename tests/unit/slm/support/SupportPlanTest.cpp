#include "slm/common/TaskSession.h"
#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/support/SupportCheck.h"
#include "slm/support/SupportPlan.h"
#include "slm/support/SupportTypes.h"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

namespace {

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-support";
    std::filesystem::create_directories(dir);
    return dir;
}

steplens::slm::layout::PlacedPart elevatedBox(const std::string& id, double sx, double sy, double sz,
                                              double tx, double ty, double tz) {
    steplens::slm::layout::PlacedPart part;
    part.id = id;
    part.localBox = steplens::slm::layout::makeBoxFromOrigin(sx, sy, sz);
    part.pose.translation = {tx, ty, tz};
    part.pose.yawRadians = 0.0;
    return part;
}

// 已摆放实心盒（成形板系），供 opened 面接触 / 分类器路径。
TopoDS_Shape elevatedBoxSolidMm(double sx, double sy, double sz, double tx, double ty, double tz) {
    const TopoDS_Shape local = BRepPrimAPI_MakeBox(sx, sy, sz).Shape();
    gp_Trsf toWorld;
    toWorld.SetTranslation(gp_Vec(tx, ty, tz));
    BRepBuilderAPI_Transform xform(local, toWorld, Standard_True);
    return xform.Shape();
}

} // namespace

TEST(SlmSupportPlan, GeneratesEditableSupportForElevatedFixture) {
    steplens::slm::support::SupportPlan plan;
    // 底面 z=20 > 0 的夹具零件。
    plan.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    EXPECT_EQ(plan.generateEditableSupports(), 1u);
    ASSERT_EQ(plan.supportCount(), 1u);
    EXPECT_FALSE(plan.supports().front().suppressed);
    const auto world = steplens::slm::support::worldAabbOf(plan.supports().front());
    EXPECT_NEAR(world.min.z, 0.0, 1e-9);
    EXPECT_NEAR(world.max.z, 20.0, 1e-9);
    EXPECT_TRUE(plan.check().mayExport());
}

TEST(SlmSupportPlan, SuppressRemovesSupportFromExportSet) {
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    const std::string id = plan.supports().front().id;
    ASSERT_TRUE(plan.suppress(id));
    EXPECT_TRUE(plan.find(id)->suppressed);
    EXPECT_TRUE(plan.exportableSupports().empty());
    EXPECT_EQ(plan.check().status, steplens::slm::support::SupportCheckStatus::EmptyActiveSet);
    EXPECT_FALSE(plan.check().mayExport());
}

TEST(SlmSupportPlan, LocalAdjustChangesMeasurableGeometry) {
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    const std::string id = plan.supports().front().id;
    const auto before = steplens::slm::support::worldAabbOf(*plan.find(id));
    ASSERT_TRUE(plan.adjust(id, 5.0, -3.0, 8.0, 7.0));
    const auto after = steplens::slm::support::worldAabbOf(*plan.find(id));
    EXPECT_NEAR(after.sizeX(), 8.0, 1e-9);
    EXPECT_NEAR(after.sizeY(), 7.0, 1e-9);
    EXPECT_NEAR(after.sizeZ(), before.sizeZ(), 1e-9);
    const double beforeCx = 0.5 * (before.min.x + before.max.x);
    const double afterCx = 0.5 * (after.min.x + after.max.x);
    const double beforeCy = 0.5 * (before.min.y + before.max.y);
    const double afterCy = 0.5 * (after.min.y + after.max.y);
    EXPECT_NEAR(afterCx - beforeCx, 5.0, 1e-9);
    EXPECT_NEAR(afterCy - beforeCy, -3.0, 1e-9);
}

TEST(SlmSupportPlan, InterferenceFailsOnDeepOverlapAndPassesOnLegalContact) {
    steplens::slm::support::SupportPlan legal;
    legal.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(legal.generateEditableSupports(), 1u);
    auto result = legal.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::Pass);
    EXPECT_TRUE(result.mayExport());

    steplens::slm::support::SupportPlan deep;
    deep.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(deep.generateEditableSupports(), 1u);
    const std::string deepId = deep.supports().front().id;
    // 局部调整：把支撑高度拉到穿入零件深处（远超附着带）。
    steplens::slm::layout::RigidPoseMm deepPose = deep.supports().front().pose;
    ASSERT_TRUE(
        deep.setGeometry(deepId, steplens::slm::layout::makeBoxFromOrigin(16.0, 12.0, 35.0), deepPose));
    result = deep.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::InterferenceFailed);
    EXPECT_NE(result.message.find("second-pass-obvious-interference"), std::string::npos);
    EXPECT_FALSE(result.mayExport());
}

// 独立打中 opened 分类器 IN 枝：须有已摆放 Solid；穿入且超 0.5 mm 附着带 → InterferenceFailed。
// 若「顶须贴 zmin」短路分类器、或删掉 supportPenetratesSolidAboveAttachmentBand，本测应失败
// （只会落到 FootprintFailed / 仅 AABB 字样，缺 classifier-in-above-attachment-band）。
TEST(SlmSupportPlan, OpenedClassifierInAboveAttachmentBandFails) {
    const double sx = 40.0;
    const double sy = 30.0;
    const double sz = 25.0;
    const double tx = 50.0;
    const double ty = 60.0;
    const double tz = 20.0;

    steplens::slm::support::SupportPlan legal;
    legal.setFixturePart(elevatedBox("fixture", sx, sy, sz, tx, ty, tz));
    legal.setPlacedFixtureShapeMm(elevatedBoxSolidMm(sx, sy, sz, tx, ty, tz));
    legal.setLoftBodyContact(false);
    ASSERT_EQ(legal.generateEditableSupports(), 1u);
    auto result = legal.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::Pass) << result.message;
    EXPECT_TRUE(result.mayExport());
    EXPECT_EQ(result.message.find("classifier-in-above-attachment-band"), std::string::npos);

    steplens::slm::support::SupportPlan penetrate;
    penetrate.setFixturePart(elevatedBox("fixture", sx, sy, sz, tx, ty, tz));
    penetrate.setPlacedFixtureShapeMm(elevatedBoxSolidMm(sx, sy, sz, tx, ty, tz));
    penetrate.setLoftBodyContact(false);
    ASSERT_EQ(penetrate.generateEditableSupports(), 1u);
    const std::string id = penetrate.supports().front().id;
    steplens::slm::layout::RigidPoseMm pose = penetrate.supports().front().pose;
    // 顶远超 zmin+0.5，中心 XY 落在 Solid 内 → 分类器 IN。
    ASSERT_TRUE(penetrate.setGeometry(id, steplens::slm::layout::makeBoxFromOrigin(16.0, 12.0, 35.0), pose));
    result = penetrate.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::InterferenceFailed)
        << result.message;
    EXPECT_NE(result.message.find("second-pass-obvious-interference"), std::string::npos) << result.message;
    EXPECT_NE(result.message.find("进入已摆放形体内部"), std::string::npos) << result.message;
    EXPECT_NE(result.message.find("classifier-in-above-attachment-band"), std::string::npos)
        << result.message;
    EXPECT_EQ(result.message.find("支撑顶面未落在已摆放形体底面附着带内"), std::string::npos)
        << result.message;
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmSupportPlan, UnsuppressedSupportPairAabbCrossFails) {
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("fixture", 80.0, 80.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    ASSERT_EQ(plan.supportCount(), 2u);
    const std::string id0 = plan.supports()[0].id;
    const std::string id1 = plan.supports()[1].id;
    steplens::slm::layout::RigidPoseMm pose0{{55.0, 65.0, 0.0}, 0.0};
    steplens::slm::layout::RigidPoseMm pose1{{58.0, 68.0, 0.0}, 0.0};
    ASSERT_TRUE(plan.setGeometry(id0, steplens::slm::layout::makeBoxFromOrigin(10.0, 10.0, 20.0), pose0));
    ASSERT_TRUE(plan.setGeometry(id1, steplens::slm::layout::makeBoxFromOrigin(10.0, 10.0, 20.0), pose1));
    const auto result = plan.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::InterferenceFailed);
    EXPECT_NE(result.message.find("second-pass-obvious-interference"), std::string::npos);
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmSupportPlan, RejectsEnvelopeOverflowAndTopFullZ420) {
    steplens::slm::support::SupportPlan overZ;
    overZ.setFixturePart(elevatedBox("fixture", 10.0, 10.0, 10.0, 10.0, 10.0, 50.0));
    ASSERT_EQ(overZ.generateEditableSupports(), 1u);
    steplens::slm::layout::RigidPoseMm tallPose{{10.0, 10.0, 0.0}, 0.0};
    ASSERT_TRUE(overZ.setGeometry(overZ.supports().front().id,
                                  steplens::slm::layout::makeBoxFromOrigin(10.0, 10.0, 500.0), tallPose));
    auto result = overZ.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::EnvelopeFailed);
    EXPECT_EQ(result.envelopeVerdict, steplens::slm::EnvelopeVerdict::RejectExceedsZ);
    EXPECT_FALSE(result.mayExport());

    steplens::slm::support::SupportPlan topFull;
    topFull.setFixturePart(elevatedBox("fixture", 10.0, 10.0, 10.0, 10.0, 10.0, 50.0));
    ASSERT_EQ(topFull.generateEditableSupports(), 1u);
    steplens::slm::layout::RigidPoseMm topPose{{10.0, 10.0, 0.0}, 0.0};
    ASSERT_TRUE(topFull.setGeometry(topFull.supports().front().id,
                                    steplens::slm::layout::makeBoxFromOrigin(10.0, 10.0, 420.0), topPose));
    result = topFull.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::EnvelopeFailed);
    EXPECT_EQ(result.envelopeVerdict, steplens::slm::EnvelopeVerdict::RejectZTopFull);
    EXPECT_FALSE(result.mayExport());

    steplens::slm::support::SupportPlan overXy;
    overXy.setFixturePart(elevatedBox("fixture", 10.0, 10.0, 10.0, 10.0, 10.0, 20.0));
    ASSERT_EQ(overXy.generateEditableSupports(), 1u);
    steplens::slm::layout::RigidPoseMm xyPose{{400.0, 10.0, 0.0}, 0.0}; // max.x = 450 > 425
    ASSERT_TRUE(overXy.setGeometry(overXy.supports().front().id,
                                   steplens::slm::layout::makeBoxFromOrigin(50.0, 50.0, 20.0), xyPose));
    result = overXy.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::EnvelopeFailed);
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmSupportPlan, FailedCheckDoesNotWriteAndSaveKeepsOriginalChecksum) {
    const auto dir = tempDir();
    const auto original = dir / "customer-part.step";
    const auto supportOut = dir / "support-result.txt";
    const auto blockedPath = dir / "should-not-write-support.txt";
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "SUPPORT-ORIGINAL-V1";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto checksum = session->original().checksum;

    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    ASSERT_TRUE(plan.check().mayExport());

    const auto rejected = plan.saveCheckedResultAs(*session, original);
    EXPECT_EQ(rejected.reason, steplens::slm::SaveRejectReason::TargetIsOriginalPath);

    const auto saved = plan.saveCheckedResultAs(*session, supportOut);
    EXPECT_EQ(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(supportOut));
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksum);
    {
        std::ifstream in(original, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(body, "SUPPORT-ORIGINAL-V1");
    }

    // 检查失败不得写出目标文件。
    steplens::slm::layout::RigidPoseMm badPose{{10.0, 10.0, 0.0}, 0.0};
    ASSERT_TRUE(plan.setGeometry(plan.supports().front().id,
                                 steplens::slm::layout::makeBoxFromOrigin(
                                     10.0, 10.0, steplens::slm::BuildEnvelopeMm::kForbiddenOneMeter),
                                 badPose));
    EXPECT_FALSE(plan.check().mayExport());
    const auto blocked = plan.saveCheckedResultAs(*session, blockedPath);
    EXPECT_NE(blocked.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blockedPath));
}
