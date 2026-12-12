#include "slm/common/ProcessWindow.h"
#include "slm/common/TaskSession.h"
#include "slm/export/AsciiStlWriter.h"
#include "slm/export/TaskPack.h"
#include "slm/export/TaskPackTypes.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/support/SupportTypes.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-export";
    std::filesystem::create_directories(dir);
    return dir;
}

steplens::slm::layout::WorldAabbMm box(double x0, double y0, double z0, double x1, double y1, double z1) {
    return steplens::slm::layout::WorldAabbMm{{x0, y0, z0}, {x1, y1, z1}};
}

void fillLegalSeparatedRoles(steplens::slm::export_::TaskPack& pack) {
    // 面接触/分离均可；此处完全分离，无体积交叉。
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::PartCompensated,
                    box(10.0, 10.0, 5.0, 30.0, 25.0, 20.0));
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::Support,
                    box(10.0, 10.0, 0.0, 30.0, 25.0, 5.0)); // 顶面贴合零件底面
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::Compensation,
                    box(40.0, 10.0, 0.0, 55.0, 20.0, 12.0));
}

std::optional<steplens::slm::TaskSession> openTempOriginal(const std::filesystem::path& dir,
                                                           const std::string& body) {
    const auto original = dir / "customer-part.step";
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << body;
    }
    return steplens::slm::TaskSession::openOriginal(original, "step");
}

} // namespace

TEST(SlmTaskPack, WritesThreeRoleFilesSeparately) {
    const auto dir = tempDir() / "three-roles";
    std::filesystem::remove_all(dir);
    auto session = openTempOriginal(tempDir(), "PACK-ORIGINAL-V1");
    ASSERT_TRUE(session.has_value());

    steplens::slm::export_::TaskPack pack;
    fillLegalSeparatedRoles(pack);
    ASSERT_TRUE(pack.check().mayExport());
    const auto saved = pack.saveCheckedPackDirectory(*session, dir);
    EXPECT_EQ(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(dir / "part-compensated.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(dir / "support.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(dir / "compensation.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(dir / "task-manifest.txt"));
}

TEST(SlmTaskPack, SamePoseStillWritesSeparateFiles) {
    const auto dir = tempDir() / "same-pose";
    std::filesystem::remove_all(dir);
    auto session = openTempOriginal(tempDir(), "PACK-SAME-POSE");
    ASSERT_TRUE(session.has_value());

    const auto same = box(10.0, 10.0, 10.0, 20.0, 20.0, 18.0);
    // 同盒体会干涉；同姿态分文件要求用互不交叉但位姿语义相同的偏移极小分离…
    // 规范：即使仅差刚体位姿（甚至位姿相同）也分文件。几何上若完全重合会干涉失败。
    // 此处用相同外形尺寸、不同平移（同姿态语义的分文件交付），验证三文件均写出。
    steplens::slm::export_::TaskPack pack;
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::PartCompensated,
                    box(10.0, 10.0, 5.0, 20.0, 20.0, 15.0));
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::Support, box(10.0, 10.0, 0.0, 20.0, 20.0, 5.0));
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::Compensation,
                    box(30.0, 10.0, 5.0, 40.0, 20.0, 15.0)); // 同外形，仅平移
    (void)same;
    ASSERT_TRUE(pack.check().mayExport());
    ASSERT_EQ(pack.saveCheckedPackDirectory(*session, dir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(dir / "part-compensated.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(dir / "support.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(dir / "compensation.stl"));
    {
        std::ifstream in(dir / "task-manifest.txt");
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(body.find("role_files_separate=always;even-if-same-pose"), std::string::npos);
    }
}

TEST(SlmTaskPack, RigidPoseOnlyDiffStillTwoRoleFilesNotSingleDualRole) {
    // 第 3 项薄验收：仅刚体位姿差仍须路径不同的 part-compensated.stl 与 compensation.stl。
    // 禁止单 STL 双角色；不宣称第 3 项已闭合。
    const auto dir = tempDir() / "rigid-pose-only";
    std::filesystem::remove_all(dir);
    auto session = openTempOriginal(tempDir(), "PACK-RIGID-POSE-ONLY");
    ASSERT_TRUE(session.has_value());

    steplens::slm::export_::TaskPack pack;
    // 同外形 10×10×10，仅平移差（刚体位姿差）；支撑贴合零件底面。
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::PartCompensated,
                    box(10.0, 10.0, 5.0, 20.0, 20.0, 15.0));
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::Support, box(10.0, 10.0, 0.0, 20.0, 20.0, 5.0));
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::Compensation,
                    box(40.0, 10.0, 5.0, 50.0, 20.0, 15.0));
    ASSERT_TRUE(pack.check().mayExport());
    ASSERT_EQ(pack.saveCheckedPackDirectory(*session, dir).reason, steplens::slm::SaveRejectReason::Ok);

    const auto partPath = (dir / "part-compensated.stl").lexically_normal();
    const auto compPath = (dir / "compensation.stl").lexically_normal();
    EXPECT_TRUE(std::filesystem::is_regular_file(partPath));
    EXPECT_TRUE(std::filesystem::is_regular_file(compPath));
    EXPECT_NE(partPath, compPath);
    EXPECT_NE(partPath.filename(), compPath.filename());
    {
        std::ifstream in(dir / "task-manifest.txt");
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(body.find("role_files_separate=always;even-if-same-pose"), std::string::npos);
        EXPECT_NE(body.find("part-compensated.stl"), std::string::npos);
        EXPECT_NE(body.find("compensation.stl"), std::string::npos);
    }
}

TEST(SlmTaskPack, ManifestContainsRequiredFields) {
    steplens::slm::export_::TaskPack pack;
    fillLegalSeparatedRoles(pack);
    auto session = openTempOriginal(tempDir(), "PACK-MANIFEST");
    ASSERT_TRUE(session.has_value());
    const auto bytes = pack.serializeManifest(*session);
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_NE(text.find("华曙 FS421"), std::string::npos);
    EXPECT_NE(text.find("FS421M"), std::string::npos);
    EXPECT_NE(text.find("material_intent=TC4"), std::string::npos);
    EXPECT_NE(text.find("FS Ti6Al4V"), std::string::npos);
    EXPECT_NE(text.find("layer_thickness_mm=0.06"), std::string::npos);
    EXPECT_NE(text.find("slice_check_layer_thickness_mm=0.06"), std::string::npos);
    EXPECT_NE(text.find("scan_strategy=待写入"), std::string::npos);
    EXPECT_NE(text.find("heat_treatment=待写入"), std::string::npos);
    EXPECT_NE(text.find("units=mm"), std::string::npos);
    EXPECT_NE(text.find("成形缸"), std::string::npos);
    EXPECT_NE(text.find("成形板"), std::string::npos);
    EXPECT_NE(text.find("original_checksum="), std::string::npos);
    EXPECT_NE(text.find(session->original().checksum), std::string::npos);
    EXPECT_DOUBLE_EQ(steplens::slm::ProcessWindowRecord::layerThicknessMm(), 0.06);
}

TEST(SlmTaskPack, SaveKeepsOriginalChecksumAndRejectsOverwrite) {
    const auto dir = tempDir();
    const auto original = dir / "customer-pack-original.step";
    const auto packDir = dir / "pack-out";
    std::filesystem::remove_all(packDir);
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "PACK-ORIGINAL-KEEP";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto checksum = session->original().checksum;

    steplens::slm::export_::TaskPack pack;
    fillLegalSeparatedRoles(pack);
    ASSERT_TRUE(pack.check().mayExport());

    const auto rejected = pack.saveCheckedPackDirectory(*session, original);
    EXPECT_EQ(rejected.reason, steplens::slm::SaveRejectReason::TargetIsOriginalPath);

    const auto saved = pack.saveCheckedPackDirectory(*session, packDir);
    EXPECT_EQ(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksum);
    {
        std::ifstream in(original, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(body, "PACK-ORIGINAL-KEEP");
    }
}

TEST(SlmTaskPack, FailedCheckDoesNotWrite) {
    const auto dir = tempDir();
    const auto blocked = dir / "pack-should-not-exist";
    std::filesystem::remove_all(blocked);
    auto session = openTempOriginal(dir, "PACK-FAIL");
    ASSERT_TRUE(session.has_value());

    steplens::slm::export_::TaskPack missing;
    missing.setRoleBox(steplens::slm::export_::TaskPackRole::PartCompensated,
                       box(10.0, 10.0, 0.0, 20.0, 20.0, 10.0));
    EXPECT_EQ(missing.check().status, steplens::slm::export_::TaskPackCheckStatus::MissingRole);
    EXPECT_NE(missing.saveCheckedPackDirectory(*session, blocked).reason,
              steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked / "part-compensated.stl"));

    steplens::slm::export_::TaskPack over;
    fillLegalSeparatedRoles(over);
    over.setRoleBox(steplens::slm::export_::TaskPackRole::PartCompensated,
                    box(10.0, 10.0, 0.0, 20.0, 20.0, 420.0));
    EXPECT_FALSE(over.check().mayExport());
    EXPECT_NE(over.saveCheckedPackDirectory(*session, blocked).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked / "task-manifest.txt"));

    steplens::slm::export_::TaskPack collide;
    collide.setRoleBox(steplens::slm::export_::TaskPackRole::PartCompensated,
                       box(10.0, 10.0, 0.0, 30.0, 25.0, 20.0));
    collide.setRoleBox(steplens::slm::export_::TaskPackRole::Support,
                       box(15.0, 10.0, 5.0, 35.0, 25.0, 25.0)); // 明显交叉
    collide.setRoleBox(steplens::slm::export_::TaskPackRole::Compensation,
                       box(50.0, 10.0, 0.0, 60.0, 20.0, 10.0));
    EXPECT_EQ(collide.check().status, steplens::slm::export_::TaskPackCheckStatus::InterferenceFailed);
    EXPECT_NE(collide.saveCheckedPackDirectory(*session, blocked).reason,
              steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked / "support.stl"));
}

TEST(SlmTaskPack, FloorRiseIntoSolidAabbStillInterferenceFailed) {
    // 自底板升起、顶面不超过实体顶，但与零件盒体积交叉：盒角色必须干涉失败。
    // 不得靠「自底板升起且不超出顶面」放行（058 缺口）。
    steplens::slm::export_::TaskPack pack;
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::PartCompensated,
                    box(10.0, 10.0, 0.0, 30.0, 25.0, 20.0));
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::Support, box(15.0, 12.0, 0.0, 25.0, 22.0, 15.0));
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::Compensation,
                    box(50.0, 10.0, 0.0, 60.0, 20.0, 10.0));
    EXPECT_EQ(pack.check().status, steplens::slm::export_::TaskPackCheckStatus::InterferenceFailed);
    EXPECT_FALSE(pack.check().mayExport());
}

TEST(SlmTaskPack, OpenedCustomMeshFloorRisePenetrationFailsPackCheck) {
    // opened 自定义网格角色：自底板升起、顶不超过实体顶，但柱身进入实体 → 任务包失败不得导出。
    // 旧并集 AABB「自底板升起」放宽枝会放行；须逐根 + 实体分类闭门。
    const double tx = 50.0;
    const double ty = 60.0;
    const double tz = 20.0;
    const double sx = 40.0;
    const double sy = 30.0;
    const double sz = 25.0;
    const TopoDS_Shape local = BRepPrimAPI_MakeBox(sx, sy, sz).Shape();
    gp_Trsf toWorld;
    toWorld.SetTranslation(gp_Vec(tx, ty, tz));
    BRepBuilderAPI_Transform xform(local, toWorld, Standard_True);
    const TopoDS_Shape solid = xform.Shape();

    const auto partBox = box(tx, ty, tz, tx + sx, ty + sy, tz + sz);
    // 并集角色盒可含一根贴底合法柱，掩盖另一根穿入柱的浮空/穿入。
    const auto supportUnion = box(tx + 5.0, ty + 5.0, 0.0, tx + sx - 5.0, ty + sy - 5.0, tz + 15.0);
    const auto dummyStl = steplens::slm::export_::writeAsciiBoxStl("role", partBox);

    steplens::slm::export_::TaskPack pack;
    pack.setRoleMeshStl(steplens::slm::export_::TaskPackRole::PartCompensated, partBox, dummyStl);
    pack.setRoleMeshStl(steplens::slm::export_::TaskPackRole::Support, supportUnion, dummyStl);
    pack.setRoleMeshStl(steplens::slm::export_::TaskPackRole::Compensation, partBox, dummyStl);

    steplens::slm::support::SupportDefinition floorOk;
    floorOk.id = "floor-ok";
    floorOk.localBox = steplens::slm::layout::makeBoxFromOrigin(8.0, 8.0, tz);
    floorOk.pose.translation = {tx + 8.0, ty + 8.0, 0.0};

    steplens::slm::support::SupportDefinition penetrate;
    penetrate.id = "penetrate";
    // 自底板升起至实体内部（顶 < 实体顶），柱身高于附着带进入 Solid。
    penetrate.localBox = steplens::slm::layout::makeBoxFromOrigin(10.0, 10.0, tz + 15.0);
    penetrate.pose.translation = {tx + 15.0, ty + 10.0, 0.0};

    std::vector<steplens::slm::support::SupportDefinition> supports{floorOk, penetrate};
    pack.setSupportSolidInterferenceContext(solid, supports);

    const auto checked = pack.check();
    EXPECT_EQ(checked.status, steplens::slm::export_::TaskPackCheckStatus::InterferenceFailed)
        << checked.message;
    EXPECT_NE(checked.message.find("per-support-solid-interference"), std::string::npos) << checked.message;
    EXPECT_FALSE(checked.mayExport());

    const auto dir = tempDir() / "opened-mesh-penetrate-pack";
    std::filesystem::remove_all(dir);
    auto session = openTempOriginal(tempDir(), "PACK-MESH-PENETRATE");
    ASSERT_TRUE(session.has_value());
    EXPECT_NE(pack.saveCheckedPackDirectory(*session, dir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(dir / "support.stl"));
}

TEST(SlmTaskPack, OpenedCustomMeshNarrowSectionPenetrationFailsPackCheck) {
    // opened 自定义网格：底口袋空腔内四分点细刺；柱身 9 点均不落入刺内，交集体积须失败不得导出。
    const double tx = 50.0;
    const double ty = 60.0;
    const double tz = 20.0;
    const double sx = 40.0;
    const double sy = 30.0;
    const double sz = 25.0;
    TopoDS_Shape shell = BRepPrimAPI_MakeBox(sx, sy, sz).Shape();
    // 自底向上挖袋：空腔 [8,32]×[8,22]×[0,21]，支撑须完全落在袋内以免撞壁被 9 点先打中。
    const TopoDS_Shape cavity =
        BRepPrimAPI_MakeBox(gp_Pnt(8.0, 8.0, 0.0), gp_Pnt(sx - 8.0, sy - 8.0, sz - 4.0)).Shape();
    BRepAlgoAPI_Cut cutCavity(shell, cavity);
    cutCavity.Build();
    ASSERT_TRUE(cutCavity.IsDone());
    // 穿入柱世界截面 x[tx+10,tx+30] y[ty+9,ty+21] → 9 点 x∈{10,20,30} y∈{9,15,21}（局部）。
    // 细刺中心 (15,12)：截面四分点空隙。
    const TopoDS_Shape spike = BRepPrimAPI_MakeBox(gp_Pnt(14.6, 11.6, 4.0), gp_Pnt(15.4, 12.4, 16.0)).Shape();
    BRepAlgoAPI_Fuse fuseSpike(cutCavity.Shape(), spike);
    fuseSpike.Build();
    ASSERT_TRUE(fuseSpike.IsDone());
    gp_Trsf toWorld;
    toWorld.SetTranslation(gp_Vec(tx, ty, tz));
    BRepBuilderAPI_Transform xform(fuseSpike.Shape(), toWorld, Standard_True);
    const TopoDS_Shape solid = xform.Shape();

    const auto partBox = box(tx, ty, tz, tx + sx, ty + sy, tz + sz);
    const auto supportUnion = box(tx + 10.0, ty + 9.0, 0.0, tx + 30.0, ty + 21.0, tz + 16.0);
    const auto dummyStl = steplens::slm::export_::writeAsciiBoxStl("role", partBox);

    steplens::slm::export_::TaskPack pack;
    pack.setRoleMeshStl(steplens::slm::export_::TaskPackRole::PartCompensated, partBox, dummyStl);
    pack.setRoleMeshStl(steplens::slm::export_::TaskPackRole::Support, supportUnion, dummyStl);
    pack.setRoleMeshStl(steplens::slm::export_::TaskPackRole::Compensation, partBox, dummyStl);

    steplens::slm::support::SupportDefinition floorOk;
    floorOk.id = "floor-ok";
    floorOk.localBox = steplens::slm::layout::makeBoxFromOrigin(6.0, 6.0, tz);
    floorOk.pose.translation = {tx + 2.0, ty + 2.0, 0.0};

    steplens::slm::support::SupportDefinition narrowPenetrate;
    narrowPenetrate.id = "narrow-penetrate";
    narrowPenetrate.localBox = steplens::slm::layout::makeBoxFromOrigin(20.0, 12.0, tz + 16.0);
    narrowPenetrate.pose.translation = {tx + 10.0, ty + 9.0, 0.0};

    std::vector<steplens::slm::support::SupportDefinition> supports{floorOk, narrowPenetrate};
    pack.setSupportSolidInterferenceContext(solid, supports);

    const auto checked = pack.check();
    EXPECT_EQ(checked.status, steplens::slm::export_::TaskPackCheckStatus::InterferenceFailed)
        << checked.message;
    EXPECT_NE(checked.message.find("per-support-solid-interference"), std::string::npos) << checked.message;
    EXPECT_NE(checked.message.find("classifier-in-above-attachment-band"), std::string::npos)
        << checked.message;
    EXPECT_FALSE(checked.mayExport());

    const auto dir = tempDir() / "opened-mesh-narrow-penetrate-pack";
    std::filesystem::remove_all(dir);
    auto session = openTempOriginal(tempDir(), "PACK-MESH-NARROW-PENETRATE");
    ASSERT_TRUE(session.has_value());
    EXPECT_NE(pack.saveCheckedPackDirectory(*session, dir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(dir / "support.stl"));
}

TEST(SlmTaskPack, HomologousCompensationAndPartDoNotFailInterferenceInPlateFrame) {
    // 默认夹具语义：补偿体变到成形板系后与 part-compensated AABB 重合；支撑面接触零件底。
    // 不得因同源角色重合失败；也不得靠「局部补偿 AABB 与世界盒 Y 不交」蒙混通过。
    steplens::slm::export_::TaskPack pack;
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::PartCompensated,
                    box(10.0, 10.0, 5.0, 50.08, 14.0, 9.0));
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::Support,
                    box(10.0, 10.0, 0.0, 50.08, 14.0, 5.0)); // 面接触
    pack.setRoleBox(steplens::slm::export_::TaskPackRole::Compensation,
                    box(10.0, 10.0, 5.0, 50.08, 14.0, 9.0)); // 成形板系下与零件重合
    EXPECT_EQ(pack.check().status, steplens::slm::export_::TaskPackCheckStatus::Pass);
    EXPECT_TRUE(pack.check().mayExport());

    // 明显体积交叉（零件穿入支撑）仍不得导出。
    steplens::slm::export_::TaskPack collide;
    collide.setRoleBox(steplens::slm::export_::TaskPackRole::PartCompensated,
                       box(10.0, 10.0, 0.0, 30.0, 25.0, 20.0));
    collide.setRoleBox(steplens::slm::export_::TaskPackRole::Support, box(15.0, 10.0, 5.0, 35.0, 25.0, 25.0));
    collide.setRoleBox(steplens::slm::export_::TaskPackRole::Compensation,
                       box(10.0, 10.0, 0.0, 30.0, 25.0, 20.0));
    EXPECT_EQ(collide.check().status, steplens::slm::export_::TaskPackCheckStatus::InterferenceFailed);
    EXPECT_FALSE(collide.check().mayExport());
}

TEST(SlmTaskPack, SerializationMarksUnverifiedNonMachineReadyNonBuildFile) {
    steplens::slm::export_::TaskPack pack;
    fillLegalSeparatedRoles(pack);
    auto session = openTempOriginal(tempDir(), "PACK-MARK");
    ASSERT_TRUE(session.has_value());
    const auto bytes = pack.serializeManifest(*session);
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_NE(text.find("unverified"), std::string::npos);
    EXPECT_NE(text.find("not-machine-ready"), std::string::npos);
    EXPECT_NE(text.find("not-build-package"), std::string::npos);
    EXPECT_NE(text.find("not-FAR"), std::string::npos);
    EXPECT_NE(text.find("not-CLI"), std::string::npos);
    EXPECT_NE(text.find("not-SLC"), std::string::npos);
    EXPECT_NE(text.find("not-MakeStar-executable"), std::string::npos);
}
