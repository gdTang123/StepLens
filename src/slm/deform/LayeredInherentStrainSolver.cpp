#include "slm/deform/LayeredInherentStrainSolver.h"

#include "slm/common/ProcessWindow.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <GProp_GProps.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>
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

void LayeredInherentStrainSolver::clearPlacedShape() {
    m_placedShapeMm.Nullify();
    m_shapeAware = false;
    m_layerProps.clear();
    m_probeStations.clear();
}

bool LayeredInherentStrainSolver::shapeAware() const noexcept {
    return m_shapeAware;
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

    m_shapeAware = true;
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

DisplacementField LayeredInherentStrainSolver::solveBuildState() const {
    const double axial = 0.5 * (m_strain.exx + m_strain.eyy);
    return sampleField(SolvePhase::Build, 0.0, axial);
}

DisplacementField LayeredInherentStrainSolver::solveReleaseStep() const {
    const double kappa = releaseCurvaturePerMm();
    const double axial = 0.5 * (m_strain.exx + m_strain.eyy);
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
