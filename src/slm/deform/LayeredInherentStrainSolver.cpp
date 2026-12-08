#include "slm/deform/LayeredInherentStrainSolver.h"

#include "slm/common/ProcessWindow.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <GProp_GProps.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <TopAbs.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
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

void LayeredInherentStrainSolver::clearProcessMesh() {
    m_meshNodes.clear();
    m_meshEdges.clear();
    m_meshRingCount = 0;
    m_meshLayerCount = 0;
    m_realMeshTwoPassMin = false;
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

std::size_t LayeredInherentStrainSolver::meshNodeCount() const noexcept {
    return m_meshNodes.size();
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
    m_realMeshTwoPassMin = true;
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
    const int layerCount = static_cast<int>(m_layerProps.size());
    std::vector<std::vector<gp_Pnt>> rings;
    rings.reserve(static_cast<std::size_t>(layerCount));
    for (int k = 0; k < layerCount; ++k) {
        const LayerSectionProps& props = m_layerProps[static_cast<std::size_t>(k)];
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

    // 同层环边 + 层间同环号柱边：固定拓扑，建造/释放共用。
    m_meshEdges.reserve(static_cast<std::size_t>(m_meshLayerCount * m_meshRingCount * 2));
    for (int k = 0; k < m_meshLayerCount; ++k) {
        for (int r = 0; r < m_meshRingCount; ++r) {
            const int i0 = k * m_meshRingCount + r;
            const int i1 = k * m_meshRingCount + ((r + 1) % m_meshRingCount);
            m_meshEdges.emplace_back(i0, i1);
            if (k + 1 < m_meshLayerCount) {
                const int iUp = (k + 1) * m_meshRingCount + r;
                m_meshEdges.emplace_back(i0, iUp);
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

Vec3Mm LayeredInherentStrainSolver::evaluateReleaseDisplacementLocal(double xLocalMm, double yLocalMm,
                                                                     double zLocalMm) const {
    (void)yLocalMm;
    (void)zLocalMm;
    const double kappa = releaseCurvaturePerMm();
    const double axial = 0.5 * (m_strain.exx + m_strain.eyy);
    return Vec3Mm{axial * xLocalMm, 0.0, 0.5 * kappa * xLocalMm * xLocalMm};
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
        solid = thru.Shape();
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

DisplacementField LayeredInherentStrainSolver::sampleMeshField(SolvePhase phase, double kappa,
                                                               double axial) const {
    DisplacementField field;
    field.phase = phase;
    field.probes.reserve(m_meshNodes.size());
    for (const MeshNode& node : m_meshNodes) {
        ProbeDisplacement p;
        p.position = {node.x, node.y, node.z};
        const double x = node.x;
        if (phase == SolvePhase::Build) {
            // 建造态：基板约束下 uz≈0；试验固有应变轴向微缩写到节点自由度。
            p.displacement = {axial * x * 0.05, 0.0, 0.0};
        } else {
            // 释放态：同一拓扑第二遍；κ 仍由试验固有应变 + 截面调制得到。
            p.displacement = {axial * x, 0.0, 0.5 * kappa * x * x};
        }
        field.probes.push_back(p);
    }
    return field;
}

DisplacementField LayeredInherentStrainSolver::solveBuildState() const {
    const double axial = 0.5 * (m_strain.exx + m_strain.eyy);
    if (m_realMeshTwoPassMin && !m_meshNodes.empty()) {
        return sampleMeshField(SolvePhase::Build, 0.0, axial);
    }
    return sampleField(SolvePhase::Build, 0.0, axial);
}

DisplacementField LayeredInherentStrainSolver::solveReleaseStep() const {
    const double kappa = releaseCurvaturePerMm();
    const double axial = 0.5 * (m_strain.exx + m_strain.eyy);
    if (m_realMeshTwoPassMin && !m_meshNodes.empty()) {
        return sampleMeshField(SolvePhase::Released, kappa, axial);
    }
    return sampleField(SolvePhase::Released, kappa, axial);
}

UniformScaleBaseline LayeredInherentStrainSolver::uniformTriaxialScaleBaseline(double scale) const {
    UniformScaleBaseline baseline;
    baseline.scale = scale;
    const DisplacementField release = solveReleaseStep();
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
