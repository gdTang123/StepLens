#include "slm/layout/LayoutTypes.h"
#include "slm/ui/TaskPackRoleGeometry.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

namespace {

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-taskpack-role-geometry-1205-088";
    std::filesystem::create_directories(dir);
    return dir;
}

void writeAsciiTriangleStl(const std::filesystem::path& path, const std::string& solidName, double ax,
                           double ay, double az, double bx, double by, double bz, double cx, double cy,
                           double cz) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "solid " << solidName << "\n";
    out << "  facet normal 0 0 1\n";
    out << "    outer loop\n";
    out << "      vertex " << ax << " " << ay << " " << az << "\n";
    out << "      vertex " << bx << " " << by << " " << bz << "\n";
    out << "      vertex " << cx << " " << cy << " " << cz << "\n";
    out << "    endloop\n";
    out << "  endfacet\n";
    out << "endsolid " << solidName << "\n";
}

void writePoseFile(const std::filesystem::path& path, double tx, double ty, double tz, double yaw) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "steplens-slm-first-pass-source-v1\n";
    out << "pose_tx=" << tx << "\n";
    out << "pose_ty=" << ty << "\n";
    out << "pose_tz=" << tz << "\n";
    out << "pose_yaw=" << yaw << "\n";
}

bool nearPoint(const steplens::slm::layout::Vec3Mm& p, double x, double y, double z, double tol) {
    return std::abs(p.x - x) <= tol && std::abs(p.y - y) <= tol && std::abs(p.z - z) <= tol;
}

} // namespace

TEST(TaskPackRoleGeometry, PlateRolesShowMeshAndCompensationUsesYawPose) {
    const auto dir = tempDir() / "happy";
    std::filesystem::create_directories(dir);
    writeAsciiTriangleStl(dir / "part-compensated.stl", "part-compensated", 10, 0, 0, 11, 0, 0, 10, 1, 0);
    writeAsciiTriangleStl(dir / "support.stl", "support", 0, 0, 0, 1, 0, 0, 0, 1, 0);
    // compensation 在局部系：(2,0,0)；位姿平移 (10,5,1)、yaw=0 → 板系 (12,5,1)
    writeAsciiTriangleStl(dir / "compensation.stl", "compensation", 2, 0, 0, 3, 0, 0, 2, 1, 0);
    writePoseFile(dir / "first-pass-source-aabb.txt", 10.0, 5.0, 1.0, 0.0);

    const auto set = steplens::slm::ui::loadTaskPackRoleGeometry(dir);
    EXPECT_EQ(set.partCompensated.status, steplens::slm::ui::TaskPackRoleLoadStatus::ShownPlateFrame);
    EXPECT_EQ(set.support.status, steplens::slm::ui::TaskPackRoleLoadStatus::ShownPlateFrame);
    EXPECT_EQ(set.compensation.status, steplens::slm::ui::TaskPackRoleLoadStatus::ShownPlateFrame);
    ASSERT_EQ(set.partCompensated.triangles.size(), 1u);
    ASSERT_EQ(set.support.triangles.size(), 1u);
    ASSERT_EQ(set.compensation.triangles.size(), 1u);
    EXPECT_TRUE(nearPoint(set.partCompensated.triangles[0].a, 10, 0, 0, 1e-9));
    EXPECT_TRUE(nearPoint(set.support.triangles[0].a, 0, 0, 0, 1e-9));
    EXPECT_TRUE(nearPoint(set.compensation.triangles[0].a, 12, 5, 1, 1e-9));
    EXPECT_TRUE(set.poseFieldsComplete);
}

TEST(TaskPackRoleGeometry, MissingPoseDoesNotShowLocalCompensationAsPlate) {
    const auto dir = tempDir() / "no-pose";
    std::filesystem::create_directories(dir);
    writeAsciiTriangleStl(dir / "part-compensated.stl", "part-compensated", 0, 0, 0, 1, 0, 0, 0, 1, 0);
    writeAsciiTriangleStl(dir / "support.stl", "support", 0, 0, 0, 1, 0, 0, 0, 1, 0);
    writeAsciiTriangleStl(dir / "compensation.stl", "compensation", 2, 0, 0, 3, 0, 0, 2, 1, 0);
    // 故意不写 first-pass-source-aabb.txt

    const auto set = steplens::slm::ui::loadTaskPackRoleGeometry(dir);
    EXPECT_EQ(set.partCompensated.status, steplens::slm::ui::TaskPackRoleLoadStatus::ShownPlateFrame);
    EXPECT_EQ(set.support.status, steplens::slm::ui::TaskPackRoleLoadStatus::ShownPlateFrame);
    EXPECT_EQ(set.compensation.status,
              steplens::slm::ui::TaskPackRoleLoadStatus::CompensationPoseUnavailable);
    EXPECT_TRUE(set.compensation.triangles.empty());
    EXPECT_FALSE(set.poseFieldsComplete);
    EXPECT_NE(set.compensation.detail.find("不得把局部坐标"), std::string::npos);
}

TEST(TaskPackRoleGeometry, IncompletePoseFieldsRefuseCompensationOverlay) {
    const auto dir = tempDir() / "partial-pose";
    std::filesystem::create_directories(dir);
    writeAsciiTriangleStl(dir / "compensation.stl", "compensation", 0, 0, 0, 1, 0, 0, 0, 1, 0);
    {
        std::ofstream out(dir / "first-pass-source-aabb.txt", std::ios::binary | std::ios::trunc);
        out << "pose_tx=1\n";
        out << "pose_ty=2\n";
        // 缺 pose_tz / pose_yaw
    }
    const auto pose = steplens::slm::ui::parseFirstPassSourcePose(dir / "first-pass-source-aabb.txt");
    EXPECT_FALSE(pose.has_value());

    const auto set = steplens::slm::ui::loadTaskPackRoleGeometry(dir);
    EXPECT_EQ(set.compensation.status,
              steplens::slm::ui::TaskPackRoleLoadStatus::CompensationPoseUnavailable);
    EXPECT_TRUE(set.compensation.triangles.empty());
}

TEST(TaskPackRoleGeometry, CompensationYawMatchesTransformLocalPointYaw) {
    const auto dir = tempDir() / "yaw";
    std::filesystem::create_directories(dir);
    const double yaw = 0.5;
    writeAsciiTriangleStl(dir / "part-compensated.stl", "part-compensated", 0, 0, 0, 1, 0, 0, 0, 1, 0);
    writeAsciiTriangleStl(dir / "support.stl", "support", 0, 0, 0, 1, 0, 0, 0, 1, 0);
    writeAsciiTriangleStl(dir / "compensation.stl", "compensation", 2, 0, 0, 2, 0, 0, 2, 0, 0);
    writePoseFile(dir / "first-pass-source-aabb.txt", 1.0, 2.0, 3.0, yaw);

    const auto set = steplens::slm::ui::loadTaskPackRoleGeometry(dir);
    ASSERT_EQ(set.compensation.status, steplens::slm::ui::TaskPackRoleLoadStatus::ShownPlateFrame);
    steplens::slm::layout::RigidPoseMm pose;
    pose.translation = {1.0, 2.0, 3.0};
    pose.yawRadians = yaw;
    const auto expected =
        steplens::slm::layout::transformLocalPointYaw(steplens::slm::layout::Vec3Mm{2.0, 0.0, 0.0}, pose);
    EXPECT_TRUE(nearPoint(set.compensation.triangles[0].a, expected.x, expected.y, expected.z, 1e-9));
}
