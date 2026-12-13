#include "slm/support/SupportCheck.h"

#include "slm/common/ProcessWindow.h"
#include "slm/layout/LayoutCheck.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <TopAbs.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace steplens::slm::support {
namespace {

SupportCheckResult failEnvelope(EnvelopeVerdict verdict, const char* message) {
    SupportCheckResult result;
    result.status = SupportCheckStatus::EnvelopeFailed;
    result.envelopeVerdict = verdict;
    result.message = message;
    return result;
}

bool xyOverlap(const layout::WorldAabbMm& a, const layout::WorldAabbMm& b) {
    return a.min.x < b.max.x && a.max.x > b.min.x && a.min.y < b.max.y && a.max.y > b.min.y;
}

// 支撑与零件：允许附着带内接触；Z 向明显穿入或整体 AABB 深交叉则失败。
bool clearInterferenceBeyondAttachment(const layout::WorldAabbMm& support, const layout::WorldAabbMm& part) {
    if (!layout::aabbsCollide(support, part)) {
        return false;
    }

    // 合法附着：XY 有重叠，且支撑顶面落在零件底面附近的附着带内。
    const bool contactOnBottom = xyOverlap(support, part) &&
                                 std::abs(support.max.z - part.min.z) <= kAttachmentBandMm + 1e-9 &&
                                 support.min.z < part.min.z + 1e-9;
    if (contactOnBottom) {
        // 支撑体不应明显伸入零件内部（超过附着带）。
        if (support.max.z > part.min.z + kAttachmentBandMm + 1e-9) {
            return true;
        }
        return false;
    }
    return true;
}

bool collectSectionWires(const TopoDS_Shape& shape, double zSample,
                         Handle(TopTools_HSequenceOfShape) * wiresOut) {
    if (wiresOut == nullptr || shape.IsNull()) {
        return false;
    }
    const gp_Pln plane(gp_Pnt(0.0, 0.0, zSample), gp_Dir(0.0, 0.0, 1.0));
    BRepAlgoAPI_Section section(shape, plane, Standard_False);
    section.ComputePCurveOn1(Standard_True);
    section.Approximation(Standard_True);
    section.Build();
    if (!section.IsDone()) {
        return false;
    }
    Handle(TopTools_HSequenceOfShape) edges = new TopTools_HSequenceOfShape();
    for (TopExp_Explorer edgeIt(section.Shape(), TopAbs_EDGE); edgeIt.More(); edgeIt.Next()) {
        edges->Append(edgeIt.Current());
    }
    if (edges->Length() == 0) {
        return false;
    }
    Handle(TopTools_HSequenceOfShape) wires;
    ShapeAnalysis_FreeBounds::ConnectEdgesToWires(edges, 1.0e-4, Standard_False, wires);
    if (wires.IsNull() || wires->Length() == 0) {
        return false;
    }
    *wiresOut = wires;
    return true;
}

std::vector<TopoDS_Face> makeFootprintFaces(const Handle(TopTools_HSequenceOfShape) & wires, double zSample) {
    std::vector<TopoDS_Face> faces;
    if (wires.IsNull()) {
        return faces;
    }
    const gp_Pln plane(gp_Pnt(0.0, 0.0, zSample), gp_Dir(0.0, 0.0, 1.0));
    for (int i = 1; i <= wires->Length(); ++i) {
        const TopoDS_Shape& w = wires->Value(i);
        if (w.IsNull() || w.ShapeType() != TopAbs_WIRE) {
            continue;
        }
        BRepBuilderAPI_MakeFace maker(plane, TopoDS::Wire(w));
        if (!maker.IsDone()) {
            continue;
        }
        faces.push_back(maker.Face());
    }
    return faces;
}

bool pointInsideAnyFootprintFace(double x, double y, double zSample, const std::vector<TopoDS_Face>& faces) {
    const gp_Pnt p(x, y, zSample);
    for (const TopoDS_Face& face : faces) {
        BRepClass_FaceClassifier classifier(face, p, 1.0e-4);
        const TopAbs_State state = classifier.State();
        if (state == TopAbs_IN || state == TopAbs_ON) {
            return true;
        }
    }
    return false;
}

bool pointInsideSolid(const TopoDS_Shape& shape, double x, double y, double zSample) {
    TopoDS_Shape solid = shape;
    if (shape.ShapeType() != TopAbs_SOLID) {
        TopExp_Explorer solidIt(shape, TopAbs_SOLID);
        if (!solidIt.More()) {
            return false;
        }
        solid = solidIt.Current();
    }
    BRepClass3d_SolidClassifier classifier(solid);
    classifier.Perform(gp_Pnt(x, y, zSample), 1.0e-6);
    const TopAbs_State state = classifier.State();
    return state == TopAbs_IN || state == TopAbs_ON;
}

bool xyInsideFootprint(const TopoDS_Shape& shape, double x, double y, double zSample,
                       const std::vector<TopoDS_Face>& faces) {
    if (pointInsideSolid(shape, x, y, zSample)) {
        return true;
    }
    return pointInsideAnyFootprintFace(x, y, zSample, faces);
}

bool supportTopCornersInsideFootprint(const SupportDefinition& support, const TopoDS_Shape& shape,
                                      double zSample, const std::vector<TopoDS_Face>& faces) {
    const layout::Vec3Mm locals[4] = {
        {support.localBox.min.x, support.localBox.min.y, support.localBox.max.z},
        {support.localBox.max.x, support.localBox.min.y, support.localBox.max.z},
        {support.localBox.max.x, support.localBox.max.y, support.localBox.max.z},
        {support.localBox.min.x, support.localBox.max.y, support.localBox.max.z},
    };
    for (const auto& local : locals) {
        const auto w = layout::transformLocalPointYaw(local, support.pose);
        if (!xyInsideFootprint(shape, w.x, w.y, zSample, faces)) {
            return false;
        }
    }
    return true;
}

} // namespace

bool supportPenetratesSolidAboveAttachmentBand(const SupportDefinition& support, const TopoDS_Shape& solid,
                                               double footprintZmin) {
    const layout::WorldAabbMm world = worldAabbOf(support);
    // 合法底面附着短路：顶未高出全局底面附着带 → 不进入柱身穿入闸（不是失败开口）。
    if (!(world.max.z > footprintZmin + kAttachmentBandMm + 1e-9)) {
        return false;
    }
    const double zLo = footprintZmin + kAttachmentBandMm + 1.0e-3;
    if (zLo > world.max.z + 1e-9) {
        // 无法构造可靠柱身高度带：按干涉失败，不得当作不穿入。
        return true;
    }
    // 顶面附着带内留给贴合闸；柱身交集体积止于顶面以下附着带。
    const double zHi = world.max.z - kAttachmentBandMm;
    const double lx0 = support.localBox.min.x;
    const double ly0 = support.localBox.min.y;
    const double lx1 = support.localBox.max.x;
    const double ly1 = support.localBox.max.y;
    if (!(lx1 > lx0 + 1.0e-12) || !(ly1 > ly0 + 1.0e-12)) {
        return true;
    }
    // 偏航绕 Z：世界 z = 局部 z + 平移 z。柱身高度限在附着带之上、顶面附着带之下。
    const double tz = support.pose.translation.z;
    double localZ0 = std::max(support.localBox.min.z, zLo - tz);
    double localZ1 = std::min(support.localBox.max.z, zHi - tz);
    if (!(localZ1 > localZ0 + 1.0e-9)) {
        // 上下附着带重叠时仍在 zLo 处留一薄片，覆盖短柱自底穿入。
        localZ0 = std::max(support.localBox.min.z, zLo - tz);
        localZ1 = std::min(support.localBox.max.z, localZ0 + 1.0e-3);
        if (!(localZ1 > localZ0 + 1.0e-12)) {
            return true;
        }
    }

    BRepPrimAPI_MakeBox boxMaker(gp_Pnt(lx0, ly0, localZ0), gp_Pnt(lx1, ly1, localZ1));
    const TopoDS_Shape boxLocal = boxMaker.Shape();
    if (boxLocal.IsNull()) {
        return true;
    }
    gp_Trsf rotate;
    if (std::abs(support.pose.yawRadians) > 1.0e-15) {
        rotate.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), support.pose.yawRadians);
    }
    gp_Trsf translate;
    translate.SetTranslation(
        gp_Vec(support.pose.translation.x, support.pose.translation.y, support.pose.translation.z));
    const gp_Trsf combined = translate.Multiplied(rotate);
    BRepBuilderAPI_Transform placed(boxLocal, combined, Standard_True);
    const TopoDS_Shape columnBody = placed.Shape();
    if (columnBody.IsNull() || solid.IsNull()) {
        return true;
    }

    BRepAlgoAPI_Common common(columnBody, solid);
    common.Build();
    if (!common.IsDone()) {
        // 布尔未完成：无法得出可靠交集体积，按穿入失败闭门。
        return true;
    }
    const TopoDS_Shape intersection = common.Shape();
    // OCCT：布尔成功且两体无体积交时，Shape 通常为非 Null 空复合体，体积为 0。
    // IsNull 表示结果句柄无效（运算失败/结果无效），不是「成功的空交集」。
    if (intersection.IsNull()) {
        return true;
    }
    GProp_GProps props;
    BRepGProp::VolumeProperties(intersection, props);
    const double volume = props.Mass();
    if (!std::isfinite(volume)) {
        return true;
    }
    // 面接触或成功空交集：体积为 0 → 不穿入。负体积不得漏判（取绝对值）。
    return std::abs(volume) > 1.0e-6;
}

namespace {

// 与网格驱动贴合闸同一套顶面 5 点：四角 + 顶面中心。
void fillSupportTopSampleLocals(const SupportDefinition& support, layout::Vec3Mm locals[5]) {
    locals[0] = {support.localBox.min.x, support.localBox.min.y, support.localBox.max.z};
    locals[1] = {support.localBox.max.x, support.localBox.min.y, support.localBox.max.z};
    locals[2] = {support.localBox.max.x, support.localBox.max.y, support.localBox.max.z};
    locals[3] = {support.localBox.min.x, support.localBox.max.y, support.localBox.max.z};
    locals[4] = {0.5 * (support.localBox.min.x + support.localBox.max.x),
                 0.5 * (support.localBox.min.y + support.localBox.max.y), support.localBox.max.z};
}

// 方案 Q：支撑顶面采样点到补偿实体表面距离须在附着带内（贴合可测）。
bool supportTopAdheresToSolidSurface(const SupportDefinition& support, const TopoDS_Shape& solid,
                                     double maxDistMm) {
    layout::Vec3Mm locals[5];
    fillSupportTopSampleLocals(support, locals);
    for (const auto& local : locals) {
        const auto w = layout::transformLocalPointYaw(local, support.pose);
        const TopoDS_Vertex vertex = BRepBuilderAPI_MakeVertex(gp_Pnt(w.x, w.y, w.z)).Vertex();
        BRepExtrema_DistShapeShape dist(vertex, solid);
        dist.Perform();
        if (!dist.IsDone() || dist.NbSolution() < 1) {
            return false;
        }
        if (dist.Value() > maxDistMm + 1.0e-6) {
            return false;
        }
    }
    return true;
}

} // namespace

void dumpSupportNearestPointDiag(const char* tag, const TopoDS_Shape& solid,
                                 const std::vector<SupportDefinition>& supports) {
    double solidMinX = 0.0;
    double solidMinY = 0.0;
    double solidMinZ = 0.0;
    double solidMaxX = 0.0;
    double solidMaxY = 0.0;
    double solidMaxZ = 0.0;
    int hasSolid = 0;
    if (!solid.IsNull()) {
        Bnd_Box box;
        BRepBndLib::Add(solid, box);
        box.SetGap(0.0);
        if (!box.IsVoid()) {
            hasSolid = 1;
            solidMinX = box.CornerMin().X();
            solidMinY = box.CornerMin().Y();
            solidMinZ = box.CornerMin().Z();
            solidMaxX = box.CornerMax().X();
            solidMaxY = box.CornerMax().Y();
            solidMaxZ = box.CornerMax().Z();
        }
    }
    std::size_t active = 0;
    for (const SupportDefinition& s : supports) {
        if (!s.suppressed) {
            ++active;
        }
    }
    std::fprintf(stderr,
                 "STEPLENS-1205-108-DIAG %s compensationSolid "
                 "world.min=(%.9g,%.9g,%.9g) world.max=(%.9g,%.9g,%.9g) hasSolid=%d "
                 "support-count=%zu activeUnsuppressed=%zu kAttachmentBandMm=%.9g\n",
                 tag != nullptr ? tag : "(null)", solidMinX, solidMinY, solidMinZ, solidMaxX, solidMaxY,
                 solidMaxZ, hasSolid, supports.size(), active, kAttachmentBandMm);

    for (const SupportDefinition& s : supports) {
        if (s.suppressed) {
            continue;
        }
        const layout::WorldAabbMm world = worldAabbOf(s);
        std::fprintf(stderr,
                     "STEPLENS-1205-108-DIAG %s id=%s "
                     "world.min=(%.9g,%.9g,%.9g) world.max=(%.9g,%.9g,%.9g)\n",
                     tag != nullptr ? tag : "(null)", s.id.c_str(), world.min.x, world.min.y, world.min.z,
                     world.max.x, world.max.y, world.max.z);

        layout::Vec3Mm locals[5];
        fillSupportTopSampleLocals(s, locals);
        double maxDist = 0.0;
        int measuredAll = hasSolid != 0 ? 1 : 0;
        for (int i = 0; i < 5; ++i) {
            const auto w = layout::transformLocalPointYaw(locals[i], s.pose);
            double distMm = 0.0;
            double nx = 0.0;
            double ny = 0.0;
            double nz = 0.0;
            int measured = 0;
            if (hasSolid != 0) {
                const TopoDS_Vertex vertex = BRepBuilderAPI_MakeVertex(gp_Pnt(w.x, w.y, w.z)).Vertex();
                BRepExtrema_DistShapeShape dist(vertex, solid);
                dist.Perform();
                if (dist.IsDone() && dist.NbSolution() >= 1) {
                    measured = 1;
                    distMm = dist.Value();
                    // 同一次 DistShapeShape：顶点为 Shape1，补偿实体为 Shape2。
                    const gp_Pnt nearest = dist.PointOnShape2(1);
                    nx = nearest.X();
                    ny = nearest.Y();
                    nz = nearest.Z();
                    maxDist = std::max(maxDist, distMm);
                } else {
                    measuredAll = 0;
                }
            } else {
                measuredAll = 0;
            }
            const double dz = nz - w.z;
            const double dx = nx - w.x;
            const double dy = ny - w.y;
            const double horiz = std::sqrt(dx * dx + dy * dy);
            std::fprintf(stderr,
                         "STEPLENS-1205-108-DIAG %s id=%s sample%d "
                         "sample=(%.9g,%.9g,%.9g) nearest=(%.9g,%.9g,%.9g) dist=%.9g dz=%.9g "
                         "horiz=%.9g measured=%d\n",
                         tag != nullptr ? tag : "(null)", s.id.c_str(), i, w.x, w.y, w.z, nx, ny, nz, distMm,
                         measured ? dz : 0.0, measured ? horiz : 0.0, measured);
        }
        const int exceedsBand = (measuredAll != 0 && maxDist > kAttachmentBandMm + 1.0e-6) ? 1 : 0;
        std::fprintf(stderr,
                     "STEPLENS-1205-108-DIAG %s id=%s maxDist=%.9g measuredAll=%d exceedsBand=%d "
                     "topZ=%.9g knownLeftTopZ=5.10125362 topZEqualsKnown=%d\n",
                     tag != nullptr ? tag : "(null)", s.id.c_str(), maxDist, measuredAll, exceedsBand,
                     world.max.z, std::abs(world.max.z - 5.10125362) <= 1.0e-6 ? 1 : 0);
    }
    std::fflush(stderr);
}

SupportCheckResult checkSupports(const std::string& deviceId, const layout::PlacedPart& part,
                                 const std::vector<SupportDefinition>& supports,
                                 const TopoDS_Shape* footprintShapeMm, bool meshDriven) {
    SupportCheckResult result;
    if (deviceId != ProcessWindowRecord::device()) {
        result.status = SupportCheckStatus::WrongDevice;
        result.message = "设备标识必须是 FS421M";
        return result;
    }
    if (part.id.empty()) {
        result.status = SupportCheckStatus::MissingPart;
        result.message = "缺少已放置零件夹具";
        return result;
    }

    const layout::WorldAabbMm partWorld = layout::worldAabbFromLocalYaw(part.localBox, part.pose);

    double footprintZmin = 0.0;
    double footprintZSample = 0.0;
    bool hasSolidFixture = false;
    bool hasNearBottomContour = false;
    std::vector<TopoDS_Face> footprintFaces;
    if (footprintShapeMm != nullptr && !footprintShapeMm->IsNull()) {
        Bnd_Box box;
        BRepBndLib::Add(*footprintShapeMm, box);
        box.SetGap(0.0);
        if (box.IsVoid()) {
            result.status = SupportCheckStatus::FootprintFailed;
            result.message = "已摆放形体包围盒无效，无法校核面接触足迹";
            return result;
        }
        footprintZmin = box.CornerMin().Z();
        const double extentZ = box.CornerMax().Z() - footprintZmin;
        footprintZSample = footprintZmin + std::min(0.2, std::max(0.05, 0.02 * extentZ));
        hasSolidFixture = true;
        Handle(TopTools_HSequenceOfShape) wires;
        if (!collectSectionWires(*footprintShapeMm, footprintZSample, &wires)) {
            // 方案 R/Q 网格驱动：近底非近平面不得在此误停；包络与穿入闸仍用实体。
            if (!meshDriven) {
                result.status = SupportCheckStatus::NonPlanarBottom;
                result.message = "已摆放形体底部无法得到稳定水平接触轮廓（非近平面底面）";
                return result;
            }
        } else {
            footprintFaces = makeFootprintFaces(wires, footprintZSample);
            if (footprintFaces.empty()) {
                if (!meshDriven) {
                    result.status = SupportCheckStatus::NonPlanarBottom;
                    result.message = "已摆放形体底部无法构造水平接触面（非近平面底面）";
                    return result;
                }
            } else {
                hasNearBottomContour = true;
            }
        }
    }

    std::size_t active = 0;
    for (const SupportDefinition& support : supports) {
        if (support.suppressed) {
            continue;
        }
        ++active;

        const layout::WorldAabbMm world = worldAabbOf(support);
        const EnvelopeVerdict extents =
            checkConservativeAabbExtentsMm(world.sizeX(), world.sizeY(), world.sizeZ());
        if (extents != EnvelopeVerdict::Accept) {
            return failEnvelope(extents, "支撑包围盒尺寸未通过保守包络规则（含 Z 不顶满 / 拒绝 1 m）");
        }
        if (world.min.x < 0.0 || world.min.y < 0.0 || world.min.z < 0.0 ||
            world.max.x > BuildEnvelopeMm::kWidthX || world.max.y > BuildEnvelopeMm::kDepthY) {
            return failEnvelope(EnvelopeVerdict::RejectExceedsXY, "支撑世界包围盒超出成形缸 XY 范围");
        }
        if (world.max.z > BuildEnvelopeMm::kHeightZ) {
            return failEnvelope(EnvelopeVerdict::RejectExceedsZ, "支撑世界包围盒 Z 超过 420 mm");
        }
        if (world.max.z == BuildEnvelopeMm::kHeightZ) {
            return failEnvelope(EnvelopeVerdict::RejectZTopFull, "支撑世界包围盒顶满 Z=420 mm");
        }

        const bool topNearGlobalZmin = std::abs(world.max.z - footprintZmin) <= kAttachmentBandMm + 1e-6;
        const bool meshDrivenOverhangTop = meshDriven && hasSolidFixture && !topNearGlobalZmin;

        // opened：柱身与实体交集体积须在近底「顶须贴 zmin」短路之前判定；合法底面附着不进入本闸。
        // 空腔与实体穿入的区分依据实体体积关系，不得只靠有限采样点，也不得靠「自底板升起」放行。
        // 网格驱动且近底截面失败时仍须走本闸，不得因放开 NonPlanarBottom 而关闭穿入闭门。
        if (hasSolidFixture &&
            supportPenetratesSolidAboveAttachmentBand(support, *footprintShapeMm, footprintZmin)) {
            result.status = SupportCheckStatus::InterferenceFailed;
            result.message = "支撑在附着带以上进入已摆放形体内部;second-pass-obvious-interference;"
                             "classifier-in-above-attachment-band";
            return result;
        }

        // 近底方案 S：AABB 附着带外交叉仍失败。网格驱动且顶贴更高悬垂下表面时，
        // 不得仅因与零件世界 AABB 体积交叉误杀空腔柱；穿入由上方交集体积闸闭门（包络闸不变）。
        if (!meshDrivenOverhangTop && clearInterferenceBeyondAttachment(world, partWorld)) {
            result.status = SupportCheckStatus::InterferenceFailed;
            result.message = "支撑与零件围拥盒明显交叉（超出接触/附着带）;second-pass-obvious-interference";
            return result;
        }

        if (hasSolidFixture) {
            if (topNearGlobalZmin) {
                // 方案 S：贴近底 zmin 的支撑继续要求近底轮廓足迹（有稳定轮廓时）。
                if (hasNearBottomContour &&
                    !supportTopCornersInsideFootprint(support, *footprintShapeMm, footprintZSample,
                                                      footprintFaces)) {
                    result.status = SupportCheckStatus::FootprintFailed;
                    result.message = "支撑顶面足迹超出已摆放形体水平底面轮廓（不得用世界 AABB 底面矩形过闸）";
                    return result;
                }
            } else if (!meshDriven) {
                // 非网格路径不得把顶面抬到全局 zmin 附着带之外。
                result.status = SupportCheckStatus::FootprintFailed;
                result.message = "支撑顶面未落在已摆放形体底面附着带内";
                return result;
            }
            // 网格驱动 + 更高悬垂顶面：不因未贴近全局 zmin 被拒；贴合闸在下方。
        }
        if (meshDriven && hasSolidFixture) {
            if (!supportTopAdheresToSolidSurface(support, *footprintShapeMm, kAttachmentBandMm)) {
                // 1205-108 临时：第二遍贴合失败时打印未抑制支撑顶面采样/最近点；不改变判定。
                dumpSupportNearestPointDiag("SupportCheck-mesh-top-adhere", *footprintShapeMm, supports);
                result.status = SupportCheckStatus::FootprintFailed;
                result.message = "支撑顶面未贴合实体下表面三角面（网格驱动贴合失败）";
                return result;
            }
        }
    }

    if (active == 0) {
        result.status = SupportCheckStatus::EmptyActiveSet;
        result.message = "无未抑制的支撑可导出";
        return result;
    }

    // 未抑制支撑两两世界 AABB 交叉（第一期纳入）。
    std::vector<layout::WorldAabbMm> activeWorlds;
    activeWorlds.reserve(supports.size());
    for (const SupportDefinition& support : supports) {
        if (support.suppressed) {
            continue;
        }
        activeWorlds.push_back(worldAabbOf(support));
    }
    for (std::size_t i = 0; i < activeWorlds.size(); ++i) {
        for (std::size_t j = i + 1; j < activeWorlds.size(); ++j) {
            if (layout::aabbsCollide(activeWorlds[i], activeWorlds[j])) {
                result.status = SupportCheckStatus::InterferenceFailed;
                result.message = "未抑制支撑世界包围盒交叉;second-pass-obvious-interference";
                return result;
            }
        }
    }

    result.status = SupportCheckStatus::Pass;
    result.message = "支撑包络与干涉检查通过（可编辑规则几何，非全自动重生成，非上机确认）";
    return result;
}

} // namespace steplens::slm::support
