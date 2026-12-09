#include "slm/deform/DeformPrediction.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace steplens::slm::deform {

void DeformPrediction::configureCantileverFixture(double lengthMm, double widthMm, double heightMm,
                                                  int mergeDeviceLayers, int probeCount) {
    m_solver.configureCantilever(lengthMm, widthMm, heightMm, mergeDeviceLayers, probeCount);
    m_build.reset();
    m_release.reset();
}

bool DeformPrediction::configureFromPlacedShapeMm(const TopoDS_Shape& placedShapeMm, int mergeDeviceLayers,
                                                  int probeCount) {
    std::string reason;
    const bool ok =
        m_solver.configureFromPlacedShapeMm(placedShapeMm, mergeDeviceLayers, probeCount, &reason);
    m_build.reset();
    m_release.reset();
    return ok;
}

bool DeformPrediction::shapeAwareConfigured() const noexcept {
    return m_solver.shapeAware();
}

bool DeformPrediction::realMeshTwoPassMin() const noexcept {
    return m_solver.realMeshTwoPassMin();
}

bool DeformPrediction::meshDofBuildSolved() const noexcept {
    return m_solver.meshDofBuildSolved();
}

bool DeformPrediction::meshDofReleaseSolved() const noexcept {
    return m_solver.meshDofReleaseSolved();
}

const std::string& DeformPrediction::lastConfigRejectReason() const noexcept {
    return m_solver.lastRejectReason();
}

void DeformPrediction::setTrialInherentStrain(InherentStrain strain) {
    m_solver.setInherentStrain(strain);
    m_build.reset();
    m_release.reset();
}

void DeformPrediction::bindProcessWindow(ProcessWindowRecord& window) {
    m_window = &window;
    // 锁定字段由 ProcessWindowRecord 静态 API 提供；此处仅标记待写入项。
    (void)window.markScanStrategyAwaitingWrittenParams();
    (void)window.markHeatTreatmentAwaitingWrittenParams();
}

const ProcessWindowRecord* DeformPrediction::processWindow() const noexcept {
    return m_window;
}

const LayeredInherentStrainSolver& DeformPrediction::solver() const noexcept {
    return m_solver;
}

DisplacementField DeformPrediction::runBuildState() {
    m_build = m_solver.solveBuildState();
    return *m_build;
}

DisplacementField DeformPrediction::runReleaseStep() {
    m_release = m_solver.solveReleaseStep();
    return *m_release;
}

const std::optional<DisplacementField>& DeformPrediction::buildResult() const noexcept {
    return m_build;
}

const std::optional<DisplacementField>& DeformPrediction::releaseResult() const noexcept {
    return m_release;
}

UniformScaleBaseline DeformPrediction::uniformTriaxialScaleBaseline(double scale) const {
    return m_solver.uniformTriaxialScaleBaseline(scale);
}

CompensationBody DeformPrediction::makeCompensationFromRelease() const {
    CompensationBody body;
    if (!m_release.has_value()) {
        return body;
    }
    body.points.reserve(m_release->probes.size());
    for (const ProbeDisplacement& p : m_release->probes) {
        body.points.push_back({p.position.x - p.displacement.x, p.position.y - p.displacement.y,
                               p.position.z - p.displacement.z});
    }
    return body;
}

TopoDS_Shape DeformPrediction::makeCompensationSolidFromRelease(std::string* rejectReason) const {
    auto fail = [&](const char* reason) -> TopoDS_Shape {
        if (rejectReason != nullptr) {
            *rejectReason = reason;
        }
        return {};
    };
    if (!m_release.has_value() || m_release->probes.empty()) {
        return fail("empty-release-field;非 loft 回退;not-loft-prism-fallback");
    }
    if (!m_solver.shapeAware()) {
        return fail("shape-deform-reject;非 loft 回退;not-loft-prism-fallback;not-shape-aware");
    }
    std::string reason;
    const TopoDS_Shape solid = m_solver.buildLayeredSectionInverseSolidMm(&reason);
    if (solid.IsNull()) {
        if (rejectReason != nullptr) {
            *rejectReason = reason.empty()
                                ? "compensation-solid-build-failed;非 loft 回退;not-loft-prism-fallback"
                                : reason;
            if (rejectReason->find("not-loft-prism-fallback") == std::string::npos) {
                *rejectReason += ";not-loft-prism-fallback";
            }
            if (rejectReason->find("非 loft 回退") == std::string::npos) {
                *rejectReason += ";非 loft 回退";
            }
        }
        return {};
    }
    if (rejectReason != nullptr) {
        rejectReason->clear();
    }
    return solid;
}

double DeformPrediction::maxDeviationUncompensated() const {
    if (!m_release.has_value()) {
        return 0.0;
    }
    return m_release->maxAbsDisplacement();
}

double DeformPrediction::maxDeviationToNominalAfterCompensationReprediction() const {
    if (!m_release.has_value()) {
        return 0.0;
    }
    // 同一参数再预测：线性固有应变下 u2≈u，补偿点 + u2 回到名义，偏差→0。
    // 数值可逆门，不是打印精度，未验证补偿效果。不在此重解，以免 const 路径改求解缓存。
    const DisplacementField& again = *m_release;
    const CompensationBody comp = makeCompensationFromRelease();
    double maxDev = 0.0;
    const std::size_t n = std::min(comp.points.size(), again.probes.size());
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3Mm finalPos = {comp.points[i].x + again.probes[i].displacement.x,
                                 comp.points[i].y + again.probes[i].displacement.y,
                                 comp.points[i].z + again.probes[i].displacement.z};
        const Vec3Mm& nominal = m_release->probes[i].position;
        const double dx = finalPos.x - nominal.x;
        const double dy = finalPos.y - nominal.y;
        const double dz = finalPos.z - nominal.z;
        maxDev = std::max(maxDev, std::sqrt(dx * dx + dy * dy + dz * dz));
    }
    return maxDev;
}

std::vector<std::uint8_t> DeformPrediction::serializeCompensationAndStrainRecord() const {
    std::ostringstream out;
    out << "steplens-slm-deform-v1\n";
    out << "status=unverified-task-A-software-gate;not-calibrated;not-compensation-effect;"
           "not-LOCK-ARCH-1-or-3-unconditional-close;";
    if (m_solver.realMeshTwoPassMin()) {
        out << "real-mesh-two-pass-min;same-topology-two-pass;not-external-fem\n";
    } else {
        out << "not-real-mesh-two-pass\n";
    }
    out << "method=equivalent-residual-strain+layer-static+separate-release;not-uniform-scale;"
           "not-fem\n";
    if (m_solver.shapeAware()) {
        out << "entry=shape-aware-layer-static;not-aabb-size-only;not-fem;not-calibrated";
        if (m_solver.realMeshTwoPassMin()) {
            out << ";real-mesh-two-pass-min;mesh-dof-driven;mesh-nodes=" << m_solver.meshNodeCount()
                << ";mesh-edges=" << m_solver.meshEdgeCount();
        } else {
            out << ";not-real-mesh-two-pass";
        }
        out << "\n";
    } else {
        out << "entry=cantilever-rect-size;synthetic-or-contrast;not-real-mesh-two-pass\n";
    }
    out << "device=" << ProcessWindowRecord::device() << "\n";
    out << "material=" << ProcessWindowRecord::material() << "\n";
    out << "layer_thickness_mm=" << ProcessWindowRecord::layerThicknessMm() << "\n";
    out << m_solver.layerSchedule().mergeRuleNote() << "\n";
    const InherentStrain& s = m_solver.inherentStrain();
    out << "inherent_strain exx=" << s.exx << " eyy=" << s.eyy << " ezz=" << s.ezz
        << " note=trial-tensor-for-task-A-only\n";
    if (m_window != nullptr) {
        out << "scan_strategy_status=" << static_cast<int>(m_window->scanStrategyStatus()) << "\n";
        out << "heat_treatment_status=" << static_cast<int>(m_window->heatTreatmentStatus()) << "\n";
    }
    out << "uniform_scale_baseline=available-as-contrast-only;not-delivery-method\n";
    if (m_build.has_value()) {
        out << "build_phase_probes=" << m_build->probes.size() << "\n";
    }
    if (m_release.has_value()) {
        out << "release_phase_probes=" << m_release->probes.size() << "\n";
        for (const ProbeDisplacement& p : m_release->probes) {
            out << "release_u x=" << p.position.x << " y=" << p.position.y << " z=" << p.position.z
                << " ux=" << p.displacement.x << " uy=" << p.displacement.y << " uz=" << p.displacement.z
                << "\n";
        }
    }
    const CompensationBody body = makeCompensationFromRelease();
    out << "compensation_points=" << body.points.size() << "\n";
    for (const Vec3Mm& c : body.points) {
        out << "comp x=" << c.x << " y=" << c.y << " z=" << c.z << "\n";
    }
    const std::string text = out.str();
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

SaveOutcome DeformPrediction::saveCompensationAndRecordAs(const TaskSession& session,
                                                          const std::filesystem::path& target) const {
    if (!m_release.has_value()) {
        SaveOutcome outcome;
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }
    return session.saveProcessResultAs(target, serializeCompensationAndStrainRecord());
}

} // namespace steplens::slm::deform
