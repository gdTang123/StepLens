#include "slm/deform/LayeredInherentStrainSolver.h"

#include "slm/common/ProcessWindow.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <GProp_GProps.hxx>
#include <Precision.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <TopAbs.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace steplens::slm::deform {
namespace {

bool expandAabbFromWire(const TopoDS_Wire& wire, double* minX, double* maxX, double* minY, double* maxY,
                        bool* firstPt) {
    if (minX == nullptr || maxX == nullptr || minY == nullptr || maxY == nullptr || firstPt == nullptr) {
        return false;
    }
    for (TopExp_Explorer edgeIt(wire, TopAbs_EDGE); edgeIt.More(); edgeIt.Next()) {
        const TopoDS_Edge edge = TopoDS::Edge(edgeIt.Current());
        if (BRep_Tool::Degenerated(edge)) {
            continue;
        }
        BRepAdaptor_Curve curve(edge);
        GCPnts_QuasiUniformDeflection discretizer(curve, 0.05);
        if (!discretizer.IsDone() || discretizer.NbPoints() < 2) {
            continue;
        }
        for (int i = 1; i <= discretizer.NbPoints(); ++i) {
            const gp_Pnt p = discretizer.Value(i);
            if (*firstPt) {
                *minX = *maxX = p.X();
                *minY = *maxY = p.Y();
                *firstPt = false;
            } else {
                *minX = std::min(*minX, p.X());
                *maxX = std::max(*maxX, p.X());
                *minY = std::min(*minY, p.Y());
                *maxY = std::max(*maxY, p.Y());
            }
        }
    }
    return !(*firstPt);
}

bool sectionPropsAtZ(const TopoDS_Shape& shape, double zMid, double* areaOut, double* aabbRectOut,
                     double* cxOut, double* cyOut) {
    if (areaOut == nullptr || aabbRectOut == nullptr || cxOut == nullptr || cyOut == nullptr ||
        shape.IsNull()) {
        return false;
    }
    const gp_Pln plane(gp_Pnt(0.0, 0.0, zMid), gp_Dir(0.0, 0.0, 1.0));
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

    double totalArea = 0.0;
    double minX = 0.0;
    double maxX = 0.0;
    double minY = 0.0;
    double maxY = 0.0;
    bool firstPt = true;
    double areaWeightedCx = 0.0;
    double areaWeightedCy = 0.0;

    for (int i = 1; i <= wires->Length(); ++i) {
        const TopoDS_Shape& w = wires->Value(i);
        if (w.IsNull() || w.ShapeType() != TopAbs_WIRE) {
            continue;
        }
        const TopoDS_Wire wire = TopoDS::Wire(w);
        BRepBuilderAPI_MakeFace faceMaker(plane, wire);
        if (!faceMaker.IsDone()) {
            continue;
        }
        GProp_GProps props;
        BRepGProp::SurfaceProperties(faceMaker.Face(), props);
        const double a = std::abs(props.Mass());
        if (!(a > 1e-12)) {
            continue;
        }
        const gp_Pnt c = props.CentreOfMass();
        totalArea += a;
        areaWeightedCx += c.X() * a;
        areaWeightedCy += c.Y() * a;
        (void)expandAabbFromWire(wire, &minX, &maxX, &minY, &maxY, &firstPt);
    }

    if (!(totalArea > 1e-12) || firstPt) {
        return false;
    }
    const double aabbRect = std::max(0.0, maxX - minX) * std::max(0.0, maxY - minY);
    if (!(aabbRect > 1e-12)) {
        return false;
    }
    *areaOut = totalArea;
    *aabbRectOut = aabbRect;
    *cxOut = areaWeightedCx / totalArea;
    *cyOut = areaWeightedCy / totalArea;
    return true;
}

bool largestSectionWireAtZ(const TopoDS_Shape& shape, double zMid, TopoDS_Wire* wireOut) {
    if (wireOut == nullptr || shape.IsNull()) {
        return false;
    }
    const gp_Pln plane(gp_Pnt(0.0, 0.0, zMid), gp_Dir(0.0, 0.0, 1.0));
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
    double bestArea = 0.0;
    TopoDS_Wire best;
    for (int i = 1; i <= wires->Length(); ++i) {
        const TopoDS_Shape& w = wires->Value(i);
        if (w.IsNull() || w.ShapeType() != TopAbs_WIRE) {
            continue;
        }
        const TopoDS_Wire wire = TopoDS::Wire(w);
        double minX = 0.0;
        double maxX = 0.0;
        double minY = 0.0;
        double maxY = 0.0;
        bool firstPt = true;
        if (!expandAabbFromWire(wire, &minX, &maxX, &minY, &maxY, &firstPt)) {
            continue;
        }
        const double area = std::max(0.0, maxX - minX) * std::max(0.0, maxY - minY);
        if (area > bestArea) {
            bestArea = area;
            best = wire;
        }
    }
    if (!(bestArea > 1e-12) || best.IsNull()) {
        return false;
    }
    *wireOut = best;
    return true;
}

// 二维凸包（单调链），保证取反截面多边形简单、与外接盒一致可填，避免自交线框导致足迹误杀。
std::vector<gp_Pnt> convexHullXy(const std::vector<gp_Pnt>& pts, double zPlane) {
    struct H {
        double x;
        double y;
    };
    std::vector<H> p;
    p.reserve(pts.size());
    for (const gp_Pnt& q : pts) {
        p.push_back({q.X(), q.Y()});
    }
    if (p.size() < 3) {
        std::vector<gp_Pnt> out;
        for (const H& h : p) {
            out.push_back(gp_Pnt(h.x, h.y, zPlane));
        }
        return out;
    }
    std::sort(p.begin(), p.end(), [](const H& a, const H& b) {
        if (a.x != b.x) {
            return a.x < b.x;
        }
        return a.y < b.y;
    });
    auto cross = [](const H& o, const H& a, const H& b) {
        return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
    };
    std::vector<H> lower;
    for (const H& pt : p) {
        while (lower.size() >= 2 && cross(lower[lower.size() - 2], lower[lower.size() - 1], pt) <= 0.0) {
            lower.pop_back();
        }
        lower.push_back(pt);
    }
    std::vector<H> upper;
    for (auto it = p.rbegin(); it != p.rend(); ++it) {
        while (upper.size() >= 2 && cross(upper[upper.size() - 2], upper[upper.size() - 1], *it) <= 0.0) {
            upper.pop_back();
        }
        upper.push_back(*it);
    }
    lower.pop_back();
    upper.pop_back();
    lower.insert(lower.end(), upper.begin(), upper.end());
    std::vector<gp_Pnt> out;
    out.reserve(lower.size());
    for (const H& h : lower) {
        out.push_back(gp_Pnt(h.x, h.y, zPlane));
    }
    return out;
}

bool discretizeWirePoints(const TopoDS_Wire& wire, int targetCount, std::vector<gp_Pnt>* pointsOut) {
    if (pointsOut == nullptr || wire.IsNull() || targetCount < 4) {
        return false;
    }
    pointsOut->clear();
    std::vector<gp_Pnt> raw;
    for (TopExp_Explorer edgeIt(wire, TopAbs_EDGE); edgeIt.More(); edgeIt.Next()) {
        const TopoDS_Edge edge = TopoDS::Edge(edgeIt.Current());
        if (BRep_Tool::Degenerated(edge)) {
            continue;
        }
        BRepAdaptor_Curve curve(edge);
        GCPnts_QuasiUniformDeflection disc(curve, 0.05);
        if (!disc.IsDone()) {
            continue;
        }
        for (int i = 1; i <= disc.NbPoints(); ++i) {
            raw.push_back(disc.Value(i));
        }
    }
    if (raw.size() < 3) {
        return false;
    }
    // 去首尾重复。
    if (raw.size() >= 2) {
        const gp_Pnt& a = raw.front();
        const gp_Pnt& b = raw.back();
        if (a.Distance(b) < 1.0e-6) {
            raw.pop_back();
        }
    }
    if (raw.size() < 3) {
        return false;
    }
    const int n = static_cast<int>(raw.size());
    pointsOut->reserve(static_cast<std::size_t>(targetCount));
    for (int i = 0; i < targetCount; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(targetCount);
        const double idx = t * static_cast<double>(n);
        const int i0 = static_cast<int>(idx) % n;
        const int i1 = (i0 + 1) % n;
        const double f = idx - std::floor(idx);
        const gp_Pnt& p0 = raw[static_cast<std::size_t>(i0)];
        const gp_Pnt& p1 = raw[static_cast<std::size_t>(i1)];
        pointsOut->push_back(gp_Pnt(p0.X() * (1.0 - f) + p1.X() * f, p0.Y() * (1.0 - f) + p1.Y() * f,
                                    p0.Z() * (1.0 - f) + p1.Z() * f));
    }
    return pointsOut->size() >= 3;
}

TopoDS_Wire wireAtConstantZ(const TopoDS_Wire& wire, double z) {
    if (wire.IsNull()) {
        return {};
    }
    BRepBuilderAPI_MakePolygon poly;
    gp_Pnt previous;
    bool have = false;
    for (BRepTools_WireExplorer exp(wire); exp.More(); exp.Next()) {
        gp_Pnt p = BRep_Tool::Pnt(exp.CurrentVertex());
        p.SetZ(z);
        if (have && p.Distance(previous) <= 1.0e-8) {
            continue;
        }
        poly.Add(p);
        previous = p;
        have = true;
    }
    if (!have) {
        return {};
    }
    poly.Close();
    if (!poly.IsDone()) {
        return {};
    }
    return poly.Wire();
}

// ThruSections 在 CheckCompatibility(false) 且各层顶点数不一致时，会在裙边接缝和
// 某一站侧壁留下不共边的孔。水平截面穿过孔就是未闭合轮廓。只给闭合自由边界补面，
// 不改已有曲面，也不放宽切片闭合判定。
TopoDS_Shape fillClosedFreeBounds(const TopoDS_Shape& solid) {
    if (solid.IsNull()) {
        return solid;
    }
    BRep_Builder builder;
    TopoDS_Compound faces;
    builder.MakeCompound(faces);
    int nFace = 0;
    for (TopExp_Explorer faceIt(solid, TopAbs_FACE); faceIt.More(); faceIt.Next()) {
        builder.Add(faces, faceIt.Current());
        ++nFace;
    }
    if (nFace == 0) {
        return solid;
    }
    // 自由边端点常几何重合但不共享顶点；用缝合容差把它们收成闭合线框。
    ShapeAnalysis_FreeBounds bounds(faces, 1.0e-4, Standard_False, Standard_True);
    const TopoDS_Compound& closed = bounds.GetClosedWires();
    std::vector<TopoDS_Face> patches;
    for (TopExp_Explorer wireIt(closed, TopAbs_WIRE); wireIt.More(); wireIt.Next()) {
        const TopoDS_Wire wire = TopoDS::Wire(wireIt.Current());
        BRepBuilderAPI_MakeFace faceMaker(wire, Standard_True);
        if (!faceMaker.IsDone()) {
            continue;
        }
        patches.push_back(faceMaker.Face());
    }
    if (patches.empty()) {
        return solid;
    }
    BRepBuilderAPI_Sewing sewer(1.0e-4);
    for (TopExp_Explorer faceIt(solid, TopAbs_FACE); faceIt.More(); faceIt.Next()) {
        sewer.Add(faceIt.Current());
    }
    for (const TopoDS_Face& patch : patches) {
        sewer.Add(patch);
    }
    sewer.Perform();
    const TopoDS_Shape sewn = sewer.SewedShape();
    if (sewn.IsNull()) {
        return solid;
    }
    if (sewn.ShapeType() == TopAbs_SOLID) {
        return sewn;
    }
    BRepBuilderAPI_MakeSolid solidMaker;
    bool anyShell = false;
    for (TopExp_Explorer shellIt(sewn, TopAbs_SHELL); shellIt.More(); shellIt.Next()) {
        solidMaker.Add(TopoDS::Shell(shellIt.Current()));
        anyShell = true;
    }
    if (!anyShell || !solidMaker.IsDone()) {
        return solid;
    }
    return solidMaker.Shape();
}

} // namespace

void LayeredInherentStrainSolver::configureCantilever(double lengthMm, double widthMm, double heightMm,
                                                      int mergeDeviceLayers, int probeCountAlongLength) {
    clearPlacedShape();
    m_lengthMm = lengthMm;
    m_widthMm = widthMm;
    m_heightMm = heightMm;
    m_originX = 0.0;
    m_originY = 0.0;
    m_originZ = 0.0;
    m_probeCount = std::max(2, probeCountAlongLength);
    m_shapeAware = false;
    m_realMeshTwoPassMin = false;
    clearMeshSolveState();
    m_lastRejectReason.clear();

    m_layers.deviceLayerMm = ProcessWindowRecord::layerThicknessMm();
    m_layers.mergeDeviceLayers = std::max(1, mergeDeviceLayers);
    m_layers.computeLayerMm = m_layers.deviceLayerMm * static_cast<double>(m_layers.mergeDeviceLayers);
    m_layers.computeLayerCount =
        std::max(1, static_cast<int>(std::ceil(m_heightMm / m_layers.computeLayerMm - 1e-12)));

    m_layerProps.clear();
    m_probeStations.clear();
    m_probeStations.reserve(static_cast<std::size_t>(m_probeCount));
    for (int i = 0; i < m_probeCount; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(m_probeCount - 1);
        ProbeStation s;
        s.x = t * m_lengthMm;
        s.y = 0.5 * m_widthMm;
        s.z = m_heightMm;
        m_probeStations.push_back(s);
    }
}

void LayeredInherentStrainSolver::clearMeshSolveState() {
    m_meshDofBuildSolved = false;
    m_meshDofReleaseSolved = false;
    m_meshBuildU.clear();
    m_meshReleaseU.clear();
    m_realMeshTwoPassMin = false;
}

void LayeredInherentStrainSolver::refreshRealMeshTwoPassFlag() {
    m_realMeshTwoPassMin = m_meshDofBuildSolved && m_meshDofReleaseSolved;
}

void LayeredInherentStrainSolver::clearProcessMesh() {
    m_meshNodes.clear();
    m_meshEdges.clear();
    m_meshRingCount = 0;
    m_meshLayerCount = 0;
    clearMeshSolveState();
}

void LayeredInherentStrainSolver::clearPlacedShape() {
    m_placedShapeMm.Nullify();
    m_shapeAware = false;
    clearProcessMesh();
    m_layerProps.clear();
    m_probeStations.clear();
}

bool LayeredInherentStrainSolver::shapeAware() const noexcept {
    return m_shapeAware;
}

bool LayeredInherentStrainSolver::realMeshTwoPassMin() const noexcept {
    return m_realMeshTwoPassMin;
}

bool LayeredInherentStrainSolver::meshDofBuildSolved() const noexcept {
    return m_meshDofBuildSolved;
}

bool LayeredInherentStrainSolver::meshDofReleaseSolved() const noexcept {
    return m_meshDofReleaseSolved;
}

std::size_t LayeredInherentStrainSolver::meshNodeCount() const noexcept {
    return m_meshNodes.size();
}

std::size_t LayeredInherentStrainSolver::meshEdgeCount() const noexcept {
    return m_meshEdges.size();
}

const std::string& LayeredInherentStrainSolver::lastRejectReason() const noexcept {
    return m_lastRejectReason;
}

bool LayeredInherentStrainSolver::configureFromPlacedShapeMm(const TopoDS_Shape& placedShapeMm,
                                                             int mergeDeviceLayers, int probeCountAlongLength,
                                                             std::string* rejectReason) {
    clearPlacedShape();
    m_lastRejectReason.clear();
    m_probeCount = std::max(2, probeCountAlongLength);

    auto fail = [&](const char* reason) {
        m_lastRejectReason = reason;
        if (rejectReason != nullptr) {
            *rejectReason = m_lastRejectReason;
        }
        m_shapeAware = false;
        m_placedShapeMm.Nullify();
        return false;
    };

    if (placedShapeMm.IsNull()) {
        return fail("shape-deform-reject;not-aabb-size-fallback;opened-without-placed-shape");
    }

    BRepBuilderAPI_Copy copier(placedShapeMm);
    m_placedShapeMm = copier.Shape();
    if (m_placedShapeMm.IsNull()) {
        return fail("shape-section-failed;not-aabb-size-fallback;copy-failed");
    }

    Bnd_Box box;
    BRepBndLib::AddOptimal(m_placedShapeMm, box, Standard_False);
    box.SetGap(0.0);
    if (box.IsVoid()) {
        return fail("shape-section-failed;not-aabb-size-fallback;void-bbox");
    }
    Standard_Real xmin = 0.0;
    Standard_Real ymin = 0.0;
    Standard_Real zmin = 0.0;
    Standard_Real xmax = 0.0;
    Standard_Real ymax = 0.0;
    Standard_Real zmax = 0.0;
    box.Get(xmin, ymin, zmin, xmax, ymax, zmax);
    const gp_Pnt lo(xmin, ymin, zmin);
    const gp_Pnt hi(xmax, ymax, zmax);
    m_originX = lo.X();
    m_originY = lo.Y();
    m_originZ = lo.Z();
    m_lengthMm = hi.X() - lo.X();
    m_widthMm = hi.Y() - lo.Y();
    m_heightMm = hi.Z() - lo.Z();
    if (!(m_lengthMm > 1e-9) || !(m_widthMm > 1e-9) || !(m_heightMm > 1e-9)) {
        return fail("shape-section-failed;not-aabb-size-fallback;degenerate-bbox");
    }

    m_layers.deviceLayerMm = ProcessWindowRecord::layerThicknessMm();
    m_layers.mergeDeviceLayers = std::max(1, mergeDeviceLayers);
    m_layers.computeLayerMm = m_layers.deviceLayerMm * static_cast<double>(m_layers.mergeDeviceLayers);
    m_layers.computeLayerCount =
        std::max(1, static_cast<int>(std::ceil(m_heightMm / m_layers.computeLayerMm - 1e-12)));

    std::string layerFail;
    if (!rebuildShapeLayerProps(&layerFail)) {
        return fail(layerFail.c_str());
    }

    std::string meshFail;
    if (!rebuildLayeredProcessMesh(&meshFail)) {
        return fail(meshFail.c_str());
    }

    m_shapeAware = true;
    // 仅拓扑建成：不得在此处置 real-mesh-two-pass-min；须待网格自由度求解成功。
    clearMeshSolveState();
    m_lastRejectReason.clear();
    if (rejectReason != nullptr) {
        rejectReason->clear();
    }
    return true;
}

bool LayeredInherentStrainSolver::rebuildShapeLayerProps(std::string* rejectReason) {
    m_layerProps.clear();
    m_layerProps.resize(static_cast<std::size_t>(m_layers.computeLayerCount));

    const double z0 = m_originZ;
    const double z1 = m_originZ + m_heightMm;
    for (int k = 0; k < m_layers.computeLayerCount; ++k) {
        const double zBottom = z0 + static_cast<double>(k) * m_layers.computeLayerMm;
        const double zTop = std::min(z1, zBottom + m_layers.computeLayerMm);
        double zMid = 0.5 * (zBottom + zTop);
        // 与形体 Z 区间相交的计划层必须采到有效截面；贴顶/贴底则略向内收。
        zMid = std::min(z1 - 1e-4, std::max(z0 + 1e-4, zMid));
        LayerSectionProps props;
        props.zMid = zMid;
        double area = 0.0;
        double aabbRect = 0.0;
        double cx = 0.0;
        double cy = 0.0;
        if (!sectionPropsAtZ(m_placedShapeMm, zMid, &area, &aabbRect, &cx, &cy) || !(area > 1e-12) ||
            !(aabbRect > 1e-12)) {
            if (rejectReason != nullptr) {
                *rejectReason = "shape-section-empty;not-aabb-size-fallback";
            }
            return false;
        }
        props.areaMm2 = area;
        props.aabbRectAreaMm2 = aabbRect;
        props.centroidX = cx;
        props.centroidY = cy;
        props.valid = true;
        m_layerProps[static_cast<std::size_t>(k)] = props;
    }

    // 探针在局部悬臂坐标系（相对 AABB 原点），供补偿 loft 与第二遍位姿同构；
    // Y 取真实截面形心相对 AABB，不得写死 W/2；Z 取形体顶。
    double topArea = 0.0;
    double topAabb = 0.0;
    double topCx = m_originX + 0.5 * m_lengthMm;
    double topCy = m_originY + 0.5 * m_widthMm;
    const double zTopSample = m_originZ + m_heightMm - std::min(0.05, 0.1 * m_heightMm);
    if (!sectionPropsAtZ(m_placedShapeMm, zTopSample, &topArea, &topAabb, &topCx, &topCy)) {
        for (int k = m_layers.computeLayerCount - 1; k >= 0; --k) {
            const auto& p = m_layerProps[static_cast<std::size_t>(k)];
            if (p.valid) {
                topCx = p.centroidX;
                topCy = p.centroidY;
                break;
            }
        }
    }
    const double localCy = topCy - m_originY;

    m_probeStations.clear();
    m_probeStations.reserve(static_cast<std::size_t>(m_probeCount));
    for (int i = 0; i < m_probeCount; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(m_probeCount - 1);
        ProbeStation s;
        s.x = t * m_lengthMm;
        s.y = localCy;
        s.z = m_heightMm;
        m_probeStations.push_back(s);
    }
    return true;
}

bool LayeredInherentStrainSolver::rebuildLayeredProcessMesh(std::string* rejectReason) {
    clearProcessMesh();
    auto fail = [&](const char* reason) {
        clearProcessMesh();
        if (rejectReason != nullptr) {
            *rejectReason = reason;
        }
        return false;
    };
    if (m_placedShapeMm.IsNull() || m_layerProps.empty()) {
        return fail("mesh-build-failed;not-aabb-size-fallback;empty-layer-props");
    }

    constexpr int kRingCount = 24;
    // 稠密消元：计算层过多时对网格层抽样，保证 DOF 可解且保留底层与顶层。
    constexpr int kMaxMeshLayers = 16;
    const int layerCount = static_cast<int>(m_layerProps.size());
    if (layerCount < 2) {
        return fail("mesh-build-failed;not-aabb-size-fallback;too-few-mesh-layers");
    }
    std::vector<int> layerIndex;
    layerIndex.reserve(static_cast<std::size_t>(std::min(layerCount, kMaxMeshLayers)));
    if (layerCount <= kMaxMeshLayers) {
        for (int k = 0; k < layerCount; ++k) {
            layerIndex.push_back(k);
        }
    } else {
        const int stride = std::max(1, (layerCount - 1) / (kMaxMeshLayers - 1));
        for (int k = 0; k < layerCount; k += stride) {
            layerIndex.push_back(k);
            if (static_cast<int>(layerIndex.size()) == kMaxMeshLayers - 1) {
                break;
            }
        }
        if (layerIndex.back() != layerCount - 1) {
            layerIndex.push_back(layerCount - 1);
        }
    }

    std::vector<std::vector<gp_Pnt>> rings;
    rings.reserve(layerIndex.size());
    for (int propIndex : layerIndex) {
        const LayerSectionProps& props = m_layerProps[static_cast<std::size_t>(propIndex)];
        if (!props.valid) {
            return fail("mesh-build-failed;not-aabb-size-fallback;invalid-layer");
        }
        TopoDS_Wire sectionWire;
        if (!largestSectionWireAtZ(m_placedShapeMm, props.zMid, &sectionWire)) {
            return fail("mesh-build-failed;not-aabb-size-fallback;section-wire-empty");
        }
        std::vector<gp_Pnt> worldPts;
        if (!discretizeWirePoints(sectionWire, kRingCount, &worldPts) ||
            static_cast<int>(worldPts.size()) != kRingCount) {
            return fail("mesh-build-failed;not-aabb-size-fallback;ring-discretize-failed");
        }
        rings.push_back(std::move(worldPts));
    }
    if (rings.size() < 2) {
        return fail("mesh-build-failed;not-aabb-size-fallback;too-few-mesh-layers");
    }

    m_meshRingCount = kRingCount;
    m_meshLayerCount = static_cast<int>(rings.size());
    m_meshNodes.reserve(static_cast<std::size_t>(m_meshLayerCount * m_meshRingCount));
    for (int k = 0; k < m_meshLayerCount; ++k) {
        for (int r = 0; r < m_meshRingCount; ++r) {
            const gp_Pnt& wp = rings[static_cast<std::size_t>(k)][static_cast<std::size_t>(r)];
            MeshNode node;
            node.x = wp.X() - m_originX;
            node.y = wp.Y() - m_originY;
            node.z = wp.Z() - m_originZ;
            node.layer = k;
            node.ring = r;
            if (!(node.z >= -1e-6) || !(node.z <= m_heightMm + 1e-3)) {
                return fail("mesh-build-failed;not-aabb-size-fallback;node-z-out-of-range");
            }
            m_meshNodes.push_back(node);
        }
    }

    // 同层环边 + 同层跨弦（环三角化）+ 层间柱边 + 双向斜撑；边进入刚度装配。
    m_meshEdges.reserve(static_cast<std::size_t>(m_meshLayerCount * m_meshRingCount * 5));
    for (int k = 0; k < m_meshLayerCount; ++k) {
        for (int r = 0; r < m_meshRingCount; ++r) {
            const int i0 = k * m_meshRingCount + r;
            const int i1 = k * m_meshRingCount + ((r + 1) % m_meshRingCount);
            const int i2 = k * m_meshRingCount + ((r + 2) % m_meshRingCount);
            m_meshEdges.push_back(MeshEdge{i0, i1});
            m_meshEdges.push_back(MeshEdge{i0, i2});
            if (k + 1 < m_meshLayerCount) {
                const int iUp = (k + 1) * m_meshRingCount + r;
                const int iBraceFwd = (k + 1) * m_meshRingCount + ((r + 1) % m_meshRingCount);
                const int iBraceBack =
                    (k + 1) * m_meshRingCount + ((r + m_meshRingCount - 1) % m_meshRingCount);
                m_meshEdges.push_back(MeshEdge{i0, iUp});
                m_meshEdges.push_back(MeshEdge{i0, iBraceFwd});
                m_meshEdges.push_back(MeshEdge{i0, iBraceBack});
            }
        }
    }

    if (m_meshNodes.size() < 8 || m_meshEdges.empty()) {
        return fail("mesh-build-failed;not-aabb-size-fallback;degenerate-mesh");
    }
    if (rejectReason != nullptr) {
        rejectReason->clear();
    }
    return true;
}

void LayeredInherentStrainSolver::setInherentStrain(InherentStrain strain) {
    m_strain = strain;
    clearMeshSolveState();
}

const InherentStrain& LayeredInherentStrainSolver::inherentStrain() const noexcept {
    return m_strain;
}

const LayerSchedule& LayeredInherentStrainSolver::layerSchedule() const noexcept {
    return m_layers;
}

double LayeredInherentStrainSolver::lengthMm() const noexcept {
    return m_lengthMm;
}

double LayeredInherentStrainSolver::heightMm() const noexcept {
    return m_heightMm;
}

double LayeredInherentStrainSolver::originXMm() const noexcept {
    return m_originX;
}

double LayeredInherentStrainSolver::originYMm() const noexcept {
    return m_originY;
}

double LayeredInherentStrainSolver::originZMm() const noexcept {
    return m_originZ;
}

Vec3Mm LayeredInherentStrainSolver::evaluateCantileverReleaseDisplacementLocal(double xLocalMm,
                                                                               double yLocalMm,
                                                                               double zLocalMm) const {
    (void)yLocalMm;
    (void)zLocalMm;
    const double kappa = releaseCurvaturePerMm();
    const double axial = 0.5 * (m_strain.exx + m_strain.eyy);
    return Vec3Mm{axial * xLocalMm, 0.0, 0.5 * kappa * xLocalMm * xLocalMm};
}

Vec3Mm LayeredInherentStrainSolver::interpolateMeshDisplacement(const std::vector<Vec3Mm>& field,
                                                                double xLocalMm, double yLocalMm,
                                                                double zLocalMm) const {
    if (field.size() != m_meshNodes.size() || m_meshNodes.empty()) {
        return {};
    }
    // 同层环上按 XY 距离反比加权；再在夹住 z 的两层之间线性插值。
    auto layerWeights = [&](int layer, double* ux, double* uy, double* uz, double* wSum) {
        *ux = *uy = *uz = *wSum = 0.0;
        if (layer < 0 || layer >= m_meshLayerCount) {
            return;
        }
        for (int r = 0; r < m_meshRingCount; ++r) {
            const int idx = layer * m_meshRingCount + r;
            const MeshNode& n = m_meshNodes[static_cast<std::size_t>(idx)];
            const double dx = n.x - xLocalMm;
            const double dy = n.y - yLocalMm;
            const double d2 = dx * dx + dy * dy;
            const double w = 1.0 / std::max(d2, 1.0e-12);
            const Vec3Mm& u = field[static_cast<std::size_t>(idx)];
            *ux += w * u.x;
            *uy += w * u.y;
            *uz += w * u.z;
            *wSum += w;
        }
        if (*wSum > 0.0) {
            *ux /= *wSum;
            *uy /= *wSum;
            *uz /= *wSum;
        }
    };

    int lo = 0;
    int hi = m_meshLayerCount - 1;
    for (int k = 0; k < m_meshLayerCount; ++k) {
        const double z = m_meshNodes[static_cast<std::size_t>(k * m_meshRingCount)].z;
        if (z <= zLocalMm) {
            lo = k;
        }
        if (z >= zLocalMm) {
            hi = k;
            break;
        }
    }
    double ux0 = 0.0;
    double uy0 = 0.0;
    double uz0 = 0.0;
    double w0 = 0.0;
    double ux1 = 0.0;
    double uy1 = 0.0;
    double uz1 = 0.0;
    double w1 = 0.0;
    layerWeights(lo, &ux0, &uy0, &uz0, &w0);
    if (hi == lo) {
        return Vec3Mm{ux0, uy0, uz0};
    }
    layerWeights(hi, &ux1, &uy1, &uz1, &w1);
    const double z0 = m_meshNodes[static_cast<std::size_t>(lo * m_meshRingCount)].z;
    const double z1 = m_meshNodes[static_cast<std::size_t>(hi * m_meshRingCount)].z;
    const double denom = z1 - z0;
    const double t = (std::abs(denom) > 1e-12) ? (zLocalMm - z0) / denom : 0.0;
    const double tc = std::min(1.0, std::max(0.0, t));
    return Vec3Mm{ux0 * (1.0 - tc) + ux1 * tc, uy0 * (1.0 - tc) + uy1 * tc, uz0 * (1.0 - tc) + uz1 * tc};
}

Vec3Mm LayeredInherentStrainSolver::evaluateReleaseDisplacementLocal(double xLocalMm, double yLocalMm,
                                                                     double zLocalMm) const {
    if (m_meshDofReleaseSolved && m_meshReleaseU.size() == m_meshNodes.size()) {
        return interpolateMeshDisplacement(m_meshReleaseU, xLocalMm, yLocalMm, zLocalMm);
    }
    return evaluateCantileverReleaseDisplacementLocal(xLocalMm, yLocalMm, zLocalMm);
}

TopoDS_Shape LayeredInherentStrainSolver::buildLayeredSectionInverseSolidMm(std::string* rejectReason) const {
    auto fail = [&](const char* reason) -> TopoDS_Shape {
        if (rejectReason != nullptr) {
            *rejectReason = reason;
        }
        return {};
    };
    if (!m_shapeAware || m_placedShapeMm.IsNull()) {
        return fail("shape-deform-reject;非 loft 回退;not-loft-prism-fallback;opened-without-placed-shape");
    }
    if (m_layers.computeLayerCount < 1 || m_layerProps.empty()) {
        return fail("shape-section-empty;非 loft 回退;not-loft-prism-fallback");
    }

    constexpr int kSamples = 48;
    const int total = m_layers.computeLayerCount;
    const int targetLayers = std::min(16, std::max(3, total));
    const int stride = std::max(1, total / targetLayers);

    struct InvLayer {
        TopoDS_Wire wire;
        double zPlane = 0.0;
        double minX = 0.0;
        double maxX = 0.0;
        double minY = 0.0;
        double maxY = 0.0;
    };
    std::vector<InvLayer> layers;
    layers.reserve(static_cast<std::size_t>(targetLayers) + 1);

    auto appendLayer = [&](int k) -> bool {
        if (static_cast<std::size_t>(k) >= m_layerProps.size() ||
            !m_layerProps[static_cast<std::size_t>(k)].valid) {
            return false;
        }
        const double zMid = m_layerProps[static_cast<std::size_t>(k)].zMid;
        TopoDS_Wire sectionWire;
        if (!largestSectionWireAtZ(m_placedShapeMm, zMid, &sectionWire)) {
            return false;
        }
        std::vector<gp_Pnt> worldPts;
        if (!discretizeWirePoints(sectionWire, kSamples, &worldPts)) {
            return false;
        }
        double sumX = 0.0;
        double sumY = 0.0;
        for (const gp_Pnt& wp : worldPts) {
            sumX += wp.X() - m_originX;
            sumY += wp.Y() - m_originY;
        }
        const double cxL = sumX / static_cast<double>(worldPts.size());
        const double cyL = sumY / static_cast<double>(worldPts.size());
        const double zL = worldPts.front().Z() - m_originZ;
        const Vec3Mm uCentroid = evaluateReleaseDisplacementLocal(cxL, cyL, zL);
        const double zPlaneWorld = (zL - uCentroid.z) + m_originZ;
        std::vector<gp_Pnt> inverted;
        inverted.reserve(worldPts.size());
        InvLayer layer;
        layer.zPlane = zPlaneWorld;
        bool firstPt = true;
        for (const gp_Pnt& wp : worldPts) {
            const double xL = wp.X() - m_originX;
            const double yL = wp.Y() - m_originY;
            const Vec3Mm u = evaluateReleaseDisplacementLocal(xL, yL, zL);
            const gp_Pnt p(wp.X() - u.x, wp.Y() - u.y, zPlaneWorld);
            inverted.push_back(p);
            if (firstPt) {
                layer.minX = layer.maxX = p.X();
                layer.minY = layer.maxY = p.Y();
                firstPt = false;
            } else {
                layer.minX = std::min(layer.minX, p.X());
                layer.maxX = std::max(layer.maxX, p.X());
                layer.minY = std::min(layer.minY, p.Y());
                layer.maxY = std::max(layer.maxY, p.Y());
            }
        }
        const std::vector<gp_Pnt> hull = convexHullXy(inverted, zPlaneWorld);
        if (hull.size() < 3 || firstPt) {
            return false;
        }
        BRepBuilderAPI_MakePolygon poly;
        for (const gp_Pnt& p : hull) {
            poly.Add(p);
        }
        poly.Close();
        if (!poly.IsDone()) {
            return false;
        }
        layer.wire = poly.Wire();
        layers.push_back(std::move(layer));
        return true;
    };

    for (int k = 0; k < total; k += stride) {
        if (!appendLayer(k)) {
            return fail("shape-section-empty;非 loft 回退;not-loft-prism-fallback");
        }
    }
    if (total > 1 && (total - 1) % stride != 0) {
        if (!appendLayer(total - 1)) {
            return fail("shape-section-empty;非 loft 回退;not-loft-prism-fallback");
        }
    }
    // 去重后按 z 排序；append 已近似递增，仍整理一次。
    std::sort(layers.begin(), layers.end(),
              [](const InvLayer& a, const InvLayer& b) { return a.zPlane < b.zPlane; });
    {
        std::vector<InvLayer> uniq;
        for (InvLayer& layer : layers) {
            if (!uniq.empty() && std::abs(uniq.back().zPlane - layer.zPlane) < 1.0e-6) {
                continue;
            }
            uniq.push_back(std::move(layer));
        }
        layers.swap(uniq);
    }
    if (layers.size() < 2) {
        return fail("compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback;too-few-layers");
    }

    // 各层 XY 外接盒相对变化小时：当前释放场 u 与 Z 无关，用底面取反截面棱柱构体（仍经分层截面校验）。
    // 变化大时走 ThruSections；禁止静默 loftTopCenterlinePrism。
    double maxAabb = 0.0;
    double minAabb = 0.0;
    bool firstAabb = true;
    for (const InvLayer& layer : layers) {
        const double a = std::max(0.0, layer.maxX - layer.minX) * std::max(0.0, layer.maxY - layer.minY);
        if (firstAabb) {
            maxAabb = minAabb = a;
            firstAabb = false;
        } else {
            maxAabb = std::max(maxAabb, a);
            minAabb = std::min(minAabb, a);
        }
    }
    const bool usePrism = maxAabb > 1e-12 && (maxAabb - minAabb) / maxAabb <= 0.08;

    TopoDS_Shape solid;
    if (usePrism) {
        const InvLayer& bottom = layers.front();
        const InvLayer& top = layers.back();
        const double height = top.zPlane - bottom.zPlane;
        if (!(height > 1e-6)) {
            return fail(
                "compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback;degenerate-height");
        }
        const gp_Pln plane(gp_Pnt(0.0, 0.0, bottom.zPlane), gp_Dir(0.0, 0.0, 1.0));
        BRepBuilderAPI_MakeFace faceMaker(plane, bottom.wire);
        if (!faceMaker.IsDone()) {
            return fail("compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback;face-failed");
        }
        TopoDS_Face face = faceMaker.Face();
        // STEP 截面线方向可能使面法向朝 −Z，棱柱体分类器会把内部判 OUT → 第二遍足迹误杀。
        const gp_Pnt insideProbe(0.5 * (bottom.minX + bottom.maxX), 0.5 * (bottom.minY + bottom.maxY),
                                 bottom.zPlane);
        BRepClass_FaceClassifier orientCls(face, insideProbe, 1.0e-4);
        if (orientCls.State() == TopAbs_OUT) {
            face.Reverse();
        }
        BRepPrimAPI_MakePrism prism(face, gp_Vec(0.0, 0.0, height), Standard_True);
        if (!prism.IsDone()) {
            return fail("compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback;prism-failed");
        }
        solid = prism.Shape();
    } else {
        BRepOffsetAPI_ThruSections thru(Standard_True, Standard_True, 1.0e-3);
        thru.CheckCompatibility(Standard_False);
        // 首层取反截面在层中面，再减去释放位移后底面悬在贴板形体之上（约 0.3 mm）。
        // 已摆放底面在 z=0 的 1e-3 内时，用同一多边形落到 z=0 再放样，补偿实体才贴板。
        // 不得落到 0 以下（包络拒绝 solidWorld.min.z<0）。
        const bool placedBottomOnPlate = m_originZ <= 1.0e-3 && m_originZ >= -1.0e-3;
        if (placedBottomOnPlate && layers.front().zPlane > 1.0e-6) {
            // 线框落在 z=0 时顶点容差会让 AddOptimal 包围盒探出 Precision::Confusion，
            // 第二遍世界 min.z<0 被包络拒绝。几何底面抬到该容差，膨胀后的底仍为 0。
            const TopoDS_Wire plateWire = wireAtConstantZ(layers.front().wire, Precision::Confusion());
            if (plateWire.IsNull()) {
                return fail(
                    "compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback;plate-wire-failed");
            }
            thru.AddWire(plateWire);
        }
        // 底面重复一小段竖直裙边，避免截口落在斜面上导致足迹小于外接盒。
        thru.AddWire(layers.front().wire);
        {
            BRepBuilderAPI_MakePolygon skirt;
            std::vector<gp_Pnt> bottomPts;
            if (!discretizeWirePoints(layers.front().wire, kSamples, &bottomPts)) {
                return fail(
                    "compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback;skirt-failed");
            }
            const double zSkirt =
                layers.front().zPlane + std::min(0.25, 0.05 * (layers.back().zPlane - layers.front().zPlane));
            for (const gp_Pnt& p : bottomPts) {
                skirt.Add(gp_Pnt(p.X(), p.Y(), zSkirt));
            }
            skirt.Close();
            if (!skirt.IsDone()) {
                return fail(
                    "compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback;skirt-wire-failed");
            }
            thru.AddWire(skirt.Wire());
        }
        for (std::size_t i = 1; i < layers.size(); ++i) {
            thru.AddWire(layers[i].wire);
        }
        thru.Build();
        if (!thru.IsDone()) {
            return fail(
                "compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback;thru-sections-failed");
        }
        solid = fillClosedFreeBounds(thru.Shape());
    }

    if (solid.IsNull()) {
        return fail("compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback;not-solid");
    }
    // 若无限远点被判在体内，说明壳朝向反了 → 面接触足迹分类器会把真实内部判 OUT。
    {
        TopoDS_Shape orientSolid = solid;
        if (orientSolid.ShapeType() != TopAbs_SOLID) {
            TopExp_Explorer solidIt(orientSolid, TopAbs_SOLID);
            if (solidIt.More()) {
                orientSolid = solidIt.Current();
            }
        }
        if (orientSolid.ShapeType() == TopAbs_SOLID) {
            BRepClass3d_SolidClassifier infiniteCls(orientSolid);
            infiniteCls.PerformInfinitePoint(1.0e-6);
            if (infiniteCls.State() == TopAbs_IN) {
                orientSolid.Reverse();
                solid = orientSolid;
            }
        }
    }
    GProp_GProps volProps;
    BRepGProp::VolumeProperties(solid, volProps);
    if (!(std::abs(volProps.Mass()) > 1e-9)) {
        return fail("compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback;degenerate-volume");
    }
    if (rejectReason != nullptr) {
        rejectReason->clear();
    }
    return solid;
}

double LayeredInherentStrainSolver::releaseCurvaturePerMm() const {
    // 按层静力（简化）：自下而上「出生」计算层；opened 路径用 A_layer/A_aabb_rect 调制层贡献。
    // 切离后反力矩释放，等价残余曲率 κ>0 → 自由端 uz>0。未验证；非打印精度。
    const double shrinkPlane = 0.5 * ((-m_strain.exx) + (-m_strain.eyy));
    if (!(shrinkPlane > 0.0) || !(m_heightMm > 0.0)) {
        return 0.0;
    }

    double substrateMomentCoeff = 0.0;
    double built = 0.0;
    for (int k = 0; k < m_layers.computeLayerCount; ++k) {
        built += m_layers.computeLayerMm;
        const double h = std::min(built, m_heightMm);
        double areaFactor = 1.0;
        if (m_shapeAware) {
            if (static_cast<std::size_t>(k) >= m_layerProps.size() ||
                !m_layerProps[static_cast<std::size_t>(k)].valid) {
                return 0.0;
            }
            const auto& props = m_layerProps[static_cast<std::size_t>(k)];
            if (!(props.aabbRectAreaMm2 > 0.0) || !(props.areaMm2 > 0.0)) {
                return 0.0;
            }
            areaFactor = props.areaMm2 / props.aabbRectAreaMm2;
        }
        const double kappaInc = 6.0 * shrinkPlane / (h * h);
        const double iFactor = h * h * h;
        substrateMomentCoeff += kappaInc * iFactor * areaFactor;
    }
    const double iFinal = m_heightMm * m_heightMm * m_heightMm;
    double kappa = substrateMomentCoeff / std::max(iFinal, 1e-18);

    const double aniso = 1.0 + 0.2 * (m_strain.ezz - m_strain.exx);
    kappa *= aniso;
    kappa *= 1.0 / (1.0 + 0.02 * static_cast<double>(m_layers.mergeDeviceLayers - 1));
    return kappa;
}

DisplacementField LayeredInherentStrainSolver::sampleField(SolvePhase phase, double kappa,
                                                           double axial) const {
    DisplacementField field;
    field.phase = phase;
    field.probes.reserve(m_probeStations.size());
    for (const ProbeStation& station : m_probeStations) {
        ProbeDisplacement p;
        p.position = {station.x, station.y, station.z};
        const double x = station.x; // 局部悬臂：根部 x=0
        if (phase == SolvePhase::Build) {
            p.displacement = {axial * x * 0.05, 0.0, 0.0};
        } else {
            p.displacement = {axial * x, 0.0, 0.5 * kappa * x * x};
        }
        field.probes.push_back(p);
    }
    return field;
}

bool LayeredInherentStrainSolver::assembleAndSolveTruss(const std::vector<char>& nodeActive,
                                                        const std::vector<char>& edgeHasStrain,
                                                        const std::vector<char>& nodeFixed,
                                                        std::vector<double>* uDofOut) const {
    if (uDofOut == nullptr || m_meshNodes.empty() || m_meshEdges.empty()) {
        return false;
    }
    const int nNodes = static_cast<int>(m_meshNodes.size());
    if (static_cast<int>(nodeActive.size()) != nNodes || static_cast<int>(nodeFixed.size()) != nNodes ||
        edgeHasStrain.size() != m_meshEdges.size()) {
        return false;
    }

    std::vector<int> freeOfDof(static_cast<std::size_t>(nNodes * 3), -1);
    std::vector<int> dofOfFree;
    dofOfFree.reserve(static_cast<std::size_t>(nNodes * 3));
    for (int i = 0; i < nNodes; ++i) {
        if (!nodeActive[static_cast<std::size_t>(i)]) {
            continue;
        }
        if (nodeFixed[static_cast<std::size_t>(i)]) {
            continue;
        }
        for (int c = 0; c < 3; ++c) {
            const int dof = i * 3 + c;
            freeOfDof[static_cast<std::size_t>(dof)] = static_cast<int>(dofOfFree.size());
            dofOfFree.push_back(dof);
        }
    }
    const int nFree = static_cast<int>(dofOfFree.size());
    if (nFree <= 0) {
        uDofOut->assign(static_cast<std::size_t>(nNodes * 3), 0.0);
        return true;
    }

    std::vector<double> K(static_cast<std::size_t>(nFree) * static_cast<std::size_t>(nFree), 0.0);
    std::vector<double> F(static_cast<std::size_t>(nFree), 0.0);
    auto addK = [&](int dofI, int dofJ, double v) {
        const int fi = freeOfDof[static_cast<std::size_t>(dofI)];
        const int fj = freeOfDof[static_cast<std::size_t>(dofJ)];
        if (fi < 0 || fj < 0) {
            return;
        }
        K[static_cast<std::size_t>(fi) * static_cast<std::size_t>(nFree) + static_cast<std::size_t>(fj)] += v;
    };
    auto addF = [&](int dof, double v) {
        const int f = freeOfDof[static_cast<std::size_t>(dof)];
        if (f < 0) {
            return;
        }
        F[static_cast<std::size_t>(f)] += v;
    };

    constexpr double kEA = 1.0;
    // 数值正则：抑制纯桁架残余刚体/机构模态导致的主元失败（相对 EA=1 可忽略）。
    constexpr double kDiagReg = 1.0e-9;
    for (int i = 0; i < nFree; ++i) {
        K[static_cast<std::size_t>(i) * static_cast<std::size_t>(nFree) + static_cast<std::size_t>(i)] +=
            kDiagReg;
    }
    for (std::size_t e = 0; e < m_meshEdges.size(); ++e) {
        const MeshEdge& edge = m_meshEdges[e];
        if (!nodeActive[static_cast<std::size_t>(edge.a)] || !nodeActive[static_cast<std::size_t>(edge.b)]) {
            continue;
        }
        const MeshNode& na = m_meshNodes[static_cast<std::size_t>(edge.a)];
        const MeshNode& nb = m_meshNodes[static_cast<std::size_t>(edge.b)];
        const double dx = nb.x - na.x;
        const double dy = nb.y - na.y;
        const double dz = nb.z - na.z;
        const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!(len > 1e-12)) {
            continue;
        }
        const double nx = dx / len;
        const double ny = dy / len;
        const double nz = dz / len;
        const double ke = kEA / len;
        const double n[3] = {nx, ny, nz};
        const int da = edge.a * 3;
        const int db = edge.b * 3;
        // Ke = (EA/L) a a^T, a = [-n; n]
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                const double cij = ke * n[i] * n[j];
                addK(da + i, da + j, cij);
                addK(db + i, db + j, cij);
                addK(da + i, db + j, -cij);
                addK(db + i, da + j, -cij);
            }
        }
        if (edgeHasStrain[e]) {
            const double epsStar = nx * nx * m_strain.exx + ny * ny * m_strain.eyy + nz * nz * m_strain.ezz;
            const double fAxial = kEA * epsStar;
            addF(da + 0, -fAxial * nx);
            addF(da + 1, -fAxial * ny);
            addF(da + 2, -fAxial * nz);
            addF(db + 0, fAxial * nx);
            addF(db + 1, fAxial * ny);
            addF(db + 2, fAxial * nz);
        }
    }

    // 带主元的稠密高斯消元。
    std::vector<double> A = K;
    std::vector<double> b = F;
    constexpr double kPivotEps = 1e-14;
    for (int col = 0; col < nFree; ++col) {
        int pivot = col;
        double best = std::abs(A[static_cast<std::size_t>(col) * static_cast<std::size_t>(nFree) +
                                 static_cast<std::size_t>(col)]);
        for (int r = col + 1; r < nFree; ++r) {
            const double v = std::abs(A[static_cast<std::size_t>(r) * static_cast<std::size_t>(nFree) +
                                        static_cast<std::size_t>(col)]);
            if (v > best) {
                best = v;
                pivot = r;
            }
        }
        if (!(best > kPivotEps)) {
            return false;
        }
        if (pivot != col) {
            for (int c = col; c < nFree; ++c) {
                std::swap(A[static_cast<std::size_t>(col) * static_cast<std::size_t>(nFree) +
                            static_cast<std::size_t>(c)],
                          A[static_cast<std::size_t>(pivot) * static_cast<std::size_t>(nFree) +
                            static_cast<std::size_t>(c)]);
            }
            std::swap(b[static_cast<std::size_t>(col)], b[static_cast<std::size_t>(pivot)]);
        }
        const double diag = A[static_cast<std::size_t>(col) * static_cast<std::size_t>(nFree) +
                              static_cast<std::size_t>(col)];
        for (int r = col + 1; r < nFree; ++r) {
            const double factor = A[static_cast<std::size_t>(r) * static_cast<std::size_t>(nFree) +
                                    static_cast<std::size_t>(col)] /
                                  diag;
            if (factor == 0.0) {
                continue;
            }
            A[static_cast<std::size_t>(r) * static_cast<std::size_t>(nFree) + static_cast<std::size_t>(col)] =
                0.0;
            for (int c = col + 1; c < nFree; ++c) {
                A[static_cast<std::size_t>(r) * static_cast<std::size_t>(nFree) +
                  static_cast<std::size_t>(c)] -=
                    factor * A[static_cast<std::size_t>(col) * static_cast<std::size_t>(nFree) +
                               static_cast<std::size_t>(c)];
            }
            b[static_cast<std::size_t>(r)] -= factor * b[static_cast<std::size_t>(col)];
        }
    }

    std::vector<double> xFree(static_cast<std::size_t>(nFree), 0.0);
    for (int i = nFree - 1; i >= 0; --i) {
        double sum = b[static_cast<std::size_t>(i)];
        for (int c = i + 1; c < nFree; ++c) {
            sum -= A[static_cast<std::size_t>(i) * static_cast<std::size_t>(nFree) +
                     static_cast<std::size_t>(c)] *
                   xFree[static_cast<std::size_t>(c)];
        }
        const double diag =
            A[static_cast<std::size_t>(i) * static_cast<std::size_t>(nFree) + static_cast<std::size_t>(i)];
        if (!(std::abs(diag) > kPivotEps)) {
            return false;
        }
        xFree[static_cast<std::size_t>(i)] = sum / diag;
        if (!std::isfinite(xFree[static_cast<std::size_t>(i)])) {
            return false;
        }
    }

    // 残差 ||Ku-F|| / max(||F||,1)
    double fNorm = 0.0;
    double rNorm = 0.0;
    for (int i = 0; i < nFree; ++i) {
        double ku = 0.0;
        for (int j = 0; j < nFree; ++j) {
            ku += K[static_cast<std::size_t>(i) * static_cast<std::size_t>(nFree) +
                    static_cast<std::size_t>(j)] *
                  xFree[static_cast<std::size_t>(j)];
        }
        const double ri = ku - F[static_cast<std::size_t>(i)];
        rNorm += ri * ri;
        fNorm += F[static_cast<std::size_t>(i)] * F[static_cast<std::size_t>(i)];
    }
    rNorm = std::sqrt(rNorm);
    fNorm = std::sqrt(fNorm);
    const double rel = rNorm / std::max(fNorm, 1.0);
    if (!(rel < 1e-6) || !std::isfinite(rel)) {
        return false;
    }

    uDofOut->assign(static_cast<std::size_t>(nNodes * 3), 0.0);
    for (int i = 0; i < nFree; ++i) {
        (*uDofOut)[static_cast<std::size_t>(dofOfFree[static_cast<std::size_t>(i)])] =
            xFree[static_cast<std::size_t>(i)];
    }
    return true;
}

bool LayeredInherentStrainSolver::solveMeshBuildAccumulated(std::vector<Vec3Mm>* uOut) {
    if (uOut == nullptr || m_meshNodes.empty() || m_meshEdges.empty() || m_meshLayerCount < 2) {
        return false;
    }
    const int nNodes = static_cast<int>(m_meshNodes.size());
    std::vector<double> uAccum(static_cast<std::size_t>(nNodes * 3), 0.0);
    std::vector<char> nodeActive(static_cast<std::size_t>(nNodes), 0);
    std::vector<char> nodeFixed(static_cast<std::size_t>(nNodes), 0);
    for (int r = 0; r < m_meshRingCount; ++r) {
        nodeFixed[static_cast<std::size_t>(r)] = 1; // 最底层基板三向固定
    }

    for (int layer = 0; layer < m_meshLayerCount; ++layer) {
        for (int r = 0; r < m_meshRingCount; ++r) {
            nodeActive[static_cast<std::size_t>(layer * m_meshRingCount + r)] = 1;
        }
        std::vector<char> edgeHasStrain(m_meshEdges.size(), 0);
        for (std::size_t e = 0; e < m_meshEdges.size(); ++e) {
            const MeshEdge& edge = m_meshEdges[e];
            if (!nodeActive[static_cast<std::size_t>(edge.a)] ||
                !nodeActive[static_cast<std::size_t>(edge.b)]) {
                continue;
            }
            const int la = m_meshNodes[static_cast<std::size_t>(edge.a)].layer;
            const int lb = m_meshNodes[static_cast<std::size_t>(edge.b)].layer;
            if (std::max(la, lb) == layer) {
                edgeHasStrain[e] = 1; // 新生层边施加固有应变
            }
        }
        std::vector<double> du;
        if (!assembleAndSolveTruss(nodeActive, edgeHasStrain, nodeFixed, &du)) {
            return false;
        }
        for (std::size_t i = 0; i < uAccum.size(); ++i) {
            uAccum[i] += du[i];
        }
    }

    uOut->resize(static_cast<std::size_t>(nNodes));
    for (int i = 0; i < nNodes; ++i) {
        (*uOut)[static_cast<std::size_t>(i)] =
            Vec3Mm{uAccum[static_cast<std::size_t>(i * 3 + 0)], uAccum[static_cast<std::size_t>(i * 3 + 1)],
                   uAccum[static_cast<std::size_t>(i * 3 + 2)]};
    }
    return true;
}

bool LayeredInherentStrainSolver::solveMeshRelease(std::vector<Vec3Mm>* uOut) {
    if (uOut == nullptr || m_meshNodes.empty() || m_meshEdges.empty()) {
        return false;
    }
    const int nNodes = static_cast<int>(m_meshNodes.size());
    std::vector<char> nodeActive(static_cast<std::size_t>(nNodes), 1);
    std::vector<char> edgeHasStrain(m_meshEdges.size(), 1); // 同一套已装配固有应变
    std::vector<char> nodeFixed(static_cast<std::size_t>(nNodes), 0);
    double xMin = m_meshNodes.front().x;
    for (const MeshNode& n : m_meshNodes) {
        xMin = std::min(xMin, n.x);
    }
    const double xTol = std::max(1e-4, 1e-6 * std::max(m_lengthMm, 1.0));
    int fixedCount = 0;
    for (int i = 0; i < nNodes; ++i) {
        if (m_meshNodes[static_cast<std::size_t>(i)].x <= xMin + xTol) {
            nodeFixed[static_cast<std::size_t>(i)] = 1; // 根部 x 最小一侧，消刚体模态
            ++fixedCount;
        }
    }
    if (fixedCount < 3) {
        return false;
    }

    std::vector<double> uDof;
    if (!assembleAndSolveTruss(nodeActive, edgeHasStrain, nodeFixed, &uDof)) {
        return false;
    }
    uOut->resize(static_cast<std::size_t>(nNodes));
    for (int i = 0; i < nNodes; ++i) {
        (*uOut)[static_cast<std::size_t>(i)] =
            Vec3Mm{uDof[static_cast<std::size_t>(i * 3 + 0)], uDof[static_cast<std::size_t>(i * 3 + 1)],
                   uDof[static_cast<std::size_t>(i * 3 + 2)]};
    }
    return true;
}

DisplacementField LayeredInherentStrainSolver::solveBuildState() {
    const double axial = 0.5 * (m_strain.exx + m_strain.eyy);
    m_meshDofBuildSolved = false;
    m_meshBuildU.clear();
    refreshRealMeshTwoPassFlag();

    if (m_shapeAware && !m_meshNodes.empty() && !m_meshEdges.empty()) {
        std::vector<Vec3Mm> uMesh;
        if (solveMeshBuildAccumulated(&uMesh) && uMesh.size() == m_meshNodes.size()) {
            m_meshBuildU = std::move(uMesh);
            m_meshDofBuildSolved = true;
            refreshRealMeshTwoPassFlag();
            DisplacementField field;
            field.phase = SolvePhase::Build;
            field.probes.reserve(m_meshNodes.size());
            for (std::size_t i = 0; i < m_meshNodes.size(); ++i) {
                ProbeDisplacement p;
                p.position = {m_meshNodes[i].x, m_meshNodes[i].y, m_meshNodes[i].z};
                p.displacement = m_meshBuildU[i];
                field.probes.push_back(p);
            }
            return field;
        }
    }
    // 网格求解失败或无网格：悬臂采样；不得写正向 real-mesh 标记。
    return sampleField(SolvePhase::Build, 0.0, axial);
}

DisplacementField LayeredInherentStrainSolver::solveReleaseStep() {
    const double kappa = releaseCurvaturePerMm();
    const double axial = 0.5 * (m_strain.exx + m_strain.eyy);
    m_meshDofReleaseSolved = false;
    m_meshReleaseU.clear();
    refreshRealMeshTwoPassFlag();

    if (m_shapeAware && !m_meshNodes.empty() && !m_meshEdges.empty()) {
        std::vector<Vec3Mm> uMesh;
        if (solveMeshRelease(&uMesh) && uMesh.size() == m_meshNodes.size()) {
            m_meshReleaseU = std::move(uMesh);
            m_meshDofReleaseSolved = true;
            refreshRealMeshTwoPassFlag();
            DisplacementField field;
            field.phase = SolvePhase::Released;
            field.probes.reserve(m_meshNodes.size());
            for (std::size_t i = 0; i < m_meshNodes.size(); ++i) {
                ProbeDisplacement p;
                p.position = {m_meshNodes[i].x, m_meshNodes[i].y, m_meshNodes[i].z};
                p.displacement = m_meshReleaseU[i];
                field.probes.push_back(p);
            }
            return field;
        }
    }
    return sampleField(SolvePhase::Released, kappa, axial);
}

UniformScaleBaseline LayeredInherentStrainSolver::uniformTriaxialScaleBaseline(double scale) const {
    UniformScaleBaseline baseline;
    baseline.scale = scale;
    // 对照基线只需要探针位置；优先用已解网格节点，否则悬臂探针站。
    if (m_meshDofReleaseSolved && m_meshReleaseU.size() == m_meshNodes.size()) {
        baseline.probes.reserve(m_meshNodes.size());
        for (const MeshNode& node : m_meshNodes) {
            ProbeDisplacement p;
            p.position = {node.x, node.y, node.z};
            p.displacement = {(scale - 1.0) * node.x, (scale - 1.0) * node.y, (scale - 1.0) * node.z};
            baseline.probes.push_back(p);
        }
        return baseline;
    }
    const double kappa = releaseCurvaturePerMm();
    const double axial = 0.5 * (m_strain.exx + m_strain.eyy);
    const DisplacementField release = sampleField(SolvePhase::Released, kappa, axial);
    baseline.probes.reserve(release.probes.size());
    for (const ProbeDisplacement& src : release.probes) {
        ProbeDisplacement p;
        p.position = src.position;
        p.displacement = {(scale - 1.0) * src.position.x, (scale - 1.0) * src.position.y,
                          (scale - 1.0) * src.position.z};
        baseline.probes.push_back(p);
    }
    return baseline;
}

} // namespace steplens::slm::deform
