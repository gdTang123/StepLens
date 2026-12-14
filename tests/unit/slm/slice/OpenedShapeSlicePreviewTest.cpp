#include "slm/common/ProcessWindow.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/slice/SlicePreview.h"
#include "slm/slice/SliceTypes.h"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <cmath>
#include <gtest/gtest.h>
#include <vector>

namespace {

TopoDS_Shape placeBox(double sx, double sy, double sz, const steplens::slm::layout::RigidPoseMm& pose) {
    TopoDS_Shape box = BRepPrimAPI_MakeBox(sx, sy, sz).Shape();
    gp_Trsf rotate;
    if (std::abs(pose.yawRadians) > 1e-15) {
        rotate.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), pose.yawRadians);
    }
    gp_Trsf translate;
    translate.SetTranslation(gp_Vec(pose.translation.x, pose.translation.y, pose.translation.z));
    const gp_Trsf combined = translate.Multiplied(rotate);
    BRepBuilderAPI_Transform placed(box, combined, Standard_True);
    return placed.Shape();
}

TopoDS_Shape placeCylinder(double radius, double height, const steplens::slm::layout::RigidPoseMm& pose) {
    // 默认圆柱沿 Z，底面圆心在原点。
    TopoDS_Shape cyl =
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), radius, height)
            .Shape();
    gp_Trsf rotate;
    if (std::abs(pose.yawRadians) > 1e-15) {
        rotate.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), pose.yawRadians);
    }
    gp_Trsf translate;
    translate.SetTranslation(gp_Vec(pose.translation.x, pose.translation.y, pose.translation.z));
    BRepBuilderAPI_Transform placed(cyl, translate.Multiplied(rotate), Standard_True);
    return placed.Shape();
}

bool pointNearAny(const steplens::slm::slice::SliceContour& c, double x, double y, double tol) {
    for (const auto& p : c.points) {
        if (std::abs(p.x - x) <= tol && std::abs(p.y - y) <= tol) {
            return true;
        }
    }
    return false;
}

bool contourMatchesRectCorners(const steplens::slm::slice::SliceContour& c,
                               const steplens::slm::layout::LocalAabbMm& local,
                               const steplens::slm::layout::RigidPoseMm& pose, double tol) {
    if (!c.closed || c.points.size() < 4) {
        return false;
    }
    const steplens::slm::layout::Vec3Mm corners[4] = {
        {local.min.x, local.min.y, 0.0},
        {local.max.x, local.min.y, 0.0},
        {local.max.x, local.max.y, 0.0},
        {local.min.x, local.max.y, 0.0},
    };
    for (const auto& corner : corners) {
        const auto w = steplens::slm::layout::transformLocalPointYaw(corner, pose);
        if (!pointNearAny(c, w.x, w.y, tol)) {
            return false;
        }
    }
    return true;
}

steplens::slm::slice::SliceContour aabbRectangle(const steplens::slm::layout::WorldAabbMm& box) {
    steplens::slm::slice::SliceContour c;
    c.closed = true;
    c.points = {
        {box.min.x, box.min.y}, {box.max.x, box.min.y}, {box.max.x, box.max.y},
        {box.min.x, box.max.y}, {box.min.x, box.min.y},
    };
    return c;
}

bool contoursSameCorners(const steplens::slm::slice::SliceContour& a,
                         const steplens::slm::slice::SliceContour& b, double tol) {
    if (a.points.size() != b.points.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.points.size(); ++i) {
        if (std::abs(a.points[i].x - b.points[i].x) > tol || std::abs(a.points[i].y - b.points[i].y) > tol) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST(SlmOpenedShapeSlicePreview, YawZeroBoxMidplaneIsPlaced10x20NotCompensationAabb) {
    steplens::slm::layout::RigidPoseMm pose;
    pose.translation = {12.0, 14.0, 5.0};
    pose.yawRadians = 0.0;
    const auto local = steplens::slm::layout::makeBoxFromOrigin(10.0, 20.0, 30.0);

    steplens::slm::slice::SlicePreview preview;
    preview.setPlacedShapeMm(placeBox(10.0, 20.0, 30.0, pose));
    preview.rebuildLayers();

    // H=30 / t=0.06 → 500 层（中面落在开区间内）。
    EXPECT_EQ(preview.layerCount(), 500u);
    EXPECT_DOUBLE_EQ(preview.layerThicknessMm(), 0.06);
    ASSERT_TRUE(preview.check().mayExport());

    const auto* mid = preview.layerAt(250);
    ASSERT_NE(mid, nullptr);
    ASSERT_FALSE(mid->contours.empty());
    EXPECT_TRUE(contourMatchesRectCorners(mid->contours.front(), local, pose, 1e-3));

    // 故意构造「第二遍补偿世界 AABB」更大矩形：不得被当成通过条件。
    steplens::slm::layout::WorldAabbMm fakeCompensationAabb{{0.0, 0.0, 5.0}, {40.0, 40.0, 35.0}};
    const auto fakeRect = aabbRectangle(fakeCompensationAabb);
    EXPECT_FALSE(contoursSameCorners(mid->contours.front(), fakeRect, 1e-3));

    const auto record = preview.serializePreviewRecord();
    const std::string text(record.begin(), record.end());
    EXPECT_NE(text.find("not-machine-ready-slice"), std::string::npos);
    EXPECT_NE(text.find("not-real-mesh-two-pass"), std::string::npos);
    EXPECT_NE(text.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
    EXPECT_NE(text.find("opened-brep-horizontal-section"), std::string::npos);
    EXPECT_NE(text.find("layer_merge=none"), std::string::npos);
}

TEST(SlmOpenedShapeSlicePreview, YawPiOver4BoxIsRotatedRectNotWorldAabbRect) {
    steplens::slm::layout::RigidPoseMm pose;
    pose.translation = {80.0, 90.0, 5.0};
    pose.yawRadians = 0.25 * 3.14159265358979323846; // π/4
    const auto local = steplens::slm::layout::makeBoxFromOrigin(10.0, 20.0, 30.0);
    const auto worldAabb = steplens::slm::layout::worldAabbFromLocalYaw(local, pose);
    EXPECT_GT(worldAabb.sizeX(), 10.0 + 1e-6);
    EXPECT_GT(worldAabb.sizeY(), 20.0 + 1e-6);

    steplens::slm::slice::SlicePreview preview;
    preview.setPlacedShapeMm(placeBox(10.0, 20.0, 30.0, pose));
    preview.rebuildLayers();
    ASSERT_GE(preview.layerCount(), 1u);
    const auto* layer = preview.layerAt(10);
    ASSERT_NE(layer, nullptr);
    ASSERT_FALSE(layer->contours.empty());
    EXPECT_TRUE(contourMatchesRectCorners(layer->contours.front(), local, pose, 1e-3));

    const auto aabbRect = aabbRectangle(worldAabb);
    EXPECT_FALSE(contourMatchesRectCorners(aabbRect, local, pose, 1e-3));
    EXPECT_FALSE(contoursSameCorners(layer->contours.front(), aabbRect, 1e-3));
}

TEST(SlmOpenedShapeSlicePreview, CylinderMidplaneIsNotAabbRectangle) {
    steplens::slm::layout::RigidPoseMm pose;
    pose.translation = {100.0, 110.0, 5.0};
    pose.yawRadians = 0.0;
    constexpr double kRadius = 5.0;
    constexpr double kHeight = 30.0;

    steplens::slm::slice::SlicePreview preview;
    preview.setPlacedShapeMm(placeCylinder(kRadius, kHeight, pose));
    preview.rebuildLayers();
    ASSERT_GE(preview.layerCount(), 1u);
    const auto* layer = preview.layerAt(100);
    ASSERT_NE(layer, nullptr);
    ASSERT_FALSE(layer->contours.empty());
    const auto& c = layer->contours.front();
    ASSERT_TRUE(c.closed);
    ASSERT_GE(c.points.size(), 8u);

    const double cx = pose.translation.x;
    const double cy = pose.translation.y;
    double rMin = 1e9;
    double rMax = 0.0;
    for (const auto& p : c.points) {
        const double r = std::hypot(p.x - cx, p.y - cy);
        rMin = std::min(rMin, r);
        rMax = std::max(rMax, r);
    }
    EXPECT_NEAR(rMin, kRadius, 0.15);
    EXPECT_NEAR(rMax, kRadius, 0.15);

    steplens::slm::layout::WorldAabbMm cylAabb{{cx - kRadius, cy - kRadius, pose.translation.z},
                                               {cx + kRadius, cy + kRadius, pose.translation.z + kHeight}};
    const auto aabbRect = aabbRectangle(cylAabb);
    // AABB 四角到圆心距离为 radius*√2，不得出现在圆截面上。
    EXPECT_FALSE(pointNearAny(c, aabbRect.points[0].x, aabbRect.points[0].y, 0.2));
    EXPECT_FALSE(pointNearAny(c, aabbRect.points[1].x, aabbRect.points[1].y, 0.2));
    EXPECT_FALSE(pointNearAny(c, aabbRect.points[2].x, aabbRect.points[2].y, 0.2));
    EXPECT_FALSE(pointNearAny(c, aabbRect.points[3].x, aabbRect.points[3].y, 0.2));
}

TEST(SlmOpenedShapeSlicePreview, NoClosedContourBlocksExportAsEmptyOrBroken) {
    steplens::slm::layout::RigidPoseMm pose;
    pose.translation = {20.0, 20.0, 5.0};
    steplens::slm::slice::SlicePreview preview;
    preview.setPlacedShapeMm(placeBox(10.0, 20.0, 30.0, pose));
    preview.setForceBrokenContourOnLayer(3);
    preview.rebuildLayers();
    const auto result = preview.check();
    EXPECT_FALSE(result.mayExport());
    EXPECT_TRUE(result.status == steplens::slm::slice::SliceCheckStatus::Disconnection ||
                result.status == steplens::slm::slice::SliceCheckStatus::EmptyLayer);
}

TEST(SlmOpenedShapeSlicePreview, SyntheticPrismPathStillUsesAabbRectangle) {
    steplens::slm::slice::SlicePreview preview;
    preview.addSolidPrism(steplens::slm::layout::WorldAabbMm{{10.0, 10.0, 5.0}, {50.0, 14.0, 9.0}});
    preview.rebuildLayers();
    ASSERT_GE(preview.layerCount(), 1u);
    const auto* layer = preview.layerAt(0);
    ASSERT_NE(layer, nullptr);
    ASSERT_EQ(layer->contours.size(), 1u);
    EXPECT_TRUE(layer->contours.front().closed);
    EXPECT_EQ(layer->contours.front().points.size(), 5u);
    EXPECT_TRUE(preview.check().mayExport());
}

// 方案 U：补偿 Solid 底面高于 0、支撑从更低高度起时，下伸层含支撑真实棱柱截面；角色分开。
TEST(SlmOpenedShapeSlicePreview, SupportBelowSolidKeepsSeparateRoleAndYawPrism) {
    steplens::slm::layout::RigidPoseMm partPose;
    partPose.translation = {40.0, 40.0, 5.0};
    partPose.yawRadians = 0.0;

    steplens::slm::slice::SupportPrismMm support;
    support.localBox = steplens::slm::layout::makeBoxFromOrigin(6.0, 4.0, 6.0);
    support.pose.translation = {42.0, 42.0, 0.0};
    support.pose.yawRadians = 0.25 * 3.14159265358979323846; // π/4

    steplens::slm::slice::SlicePreview preview;
    preview.setPlacedShapeMm(placeBox(10.0, 20.0, 30.0, partPose));
    preview.markSlicingCompensationSolid(true);
    preview.setSupportPrisms({support});
    preview.rebuildLayers();

    ASSERT_GE(preview.layerCount(), 1u);
    // 层下界应落到支撑世界底面，而非写死 0 或仅用实体底 5。
    EXPECT_NEAR(preview.layers().front().zBottomMm, 0.0, 1e-9);

    bool foundSupportBelowSolid = false;
    bool foundPartAboveSolid = false;
    for (const auto& layer : preview.layers()) {
        if (layer.zMidMm > 0.0 + 1e-9 && layer.zMidMm < 5.0 - 1e-9) {
            std::size_t supportCount = 0;
            std::size_t partCount = 0;
            for (const auto& c : layer.contours) {
                if (c.role == steplens::slm::slice::SliceContourRole::Support) {
                    ++supportCount;
                    EXPECT_TRUE(contourMatchesRectCorners(c, support.localBox, support.pose, 1e-3));
                    const auto worldAabb =
                        steplens::slm::layout::worldAabbFromLocalYaw(support.localBox, support.pose);
                    EXPECT_FALSE(contoursSameCorners(c, aabbRectangle(worldAabb), 1e-3));
                } else if (c.role == steplens::slm::slice::SliceContourRole::Part) {
                    ++partCount;
                }
            }
            EXPECT_EQ(supportCount, 1u);
            EXPECT_EQ(partCount, 0u);
            foundSupportBelowSolid = true;
        }
        if (layer.zMidMm > 5.0 + 1e-9 && layer.zMidMm < 5.0 + 1.0) {
            std::size_t supportCount = 0;
            std::size_t partCount = 0;
            for (const auto& c : layer.contours) {
                if (c.role == steplens::slm::slice::SliceContourRole::Support) {
                    ++supportCount;
                } else if (c.role == steplens::slm::slice::SliceContourRole::Part) {
                    ++partCount;
                }
            }
            EXPECT_GE(partCount, 1u);
            EXPECT_EQ(supportCount, 1u); // 支撑顶到 z=6，仍与实体重叠一段
            foundPartAboveSolid = true;
        }
    }
    EXPECT_TRUE(foundSupportBelowSolid);
    EXPECT_TRUE(foundPartAboveSolid);
    EXPECT_TRUE(preview.check().mayExport());

    const auto record = preview.serializePreviewRecord();
    const std::string text(record.begin(), record.end());
    EXPECT_NE(text.find("slice-compensation-solid"), std::string::npos);
    EXPECT_NE(text.find("role=support"), std::string::npos);
    EXPECT_NE(text.find("role=part"), std::string::npos);
    EXPECT_NE(text.find("not-machine-ready-slice"), std::string::npos);
}

TEST(SlmOpenedShapeSlicePreview, NoSupportPrismsMeansNoSupportContours) {
    steplens::slm::layout::RigidPoseMm pose;
    pose.translation = {20.0, 20.0, 5.0};
    steplens::slm::slice::SlicePreview preview;
    preview.setPlacedShapeMm(placeBox(10.0, 20.0, 12.0, pose));
    preview.markSlicingCompensationSolid(true);
    preview.rebuildLayers();
    ASSERT_GE(preview.layerCount(), 1u);
    for (const auto& layer : preview.layers()) {
        for (const auto& c : layer.contours) {
            EXPECT_EQ(c.role, steplens::slm::slice::SliceContourRole::Part);
        }
    }
    const auto record = preview.serializePreviewRecord();
    const std::string text(record.begin(), record.end());
    EXPECT_NE(text.find("support_prisms=0"), std::string::npos);
    EXPECT_EQ(text.find("role=support"), std::string::npos);
}
