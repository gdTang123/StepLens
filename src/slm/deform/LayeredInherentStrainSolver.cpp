#include "slm/deform/LayeredInherentStrainSolver.h"

#include "slm/common/ProcessWindow.h"

#include <algorithm>
#include <cmath>

namespace steplens::slm::deform {

void LayeredInherentStrainSolver::configureCantilever(double lengthMm, double widthMm, double heightMm,
                                                      int mergeDeviceLayers, int probeCountAlongLength) {
    m_lengthMm = lengthMm;
    m_widthMm = widthMm;
    m_heightMm = heightMm;
    m_probeCount = std::max(2, probeCountAlongLength);

    m_layers.deviceLayerMm = ProcessWindowRecord::layerThicknessMm();
    m_layers.mergeDeviceLayers = std::max(1, mergeDeviceLayers);
    m_layers.computeLayerMm = m_layers.deviceLayerMm * static_cast<double>(m_layers.mergeDeviceLayers);
    m_layers.computeLayerCount =
        std::max(1, static_cast<int>(std::ceil(m_heightMm / m_layers.computeLayerMm - 1e-12)));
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
    // 按层静力（简化）：自下而上「出生」计算层，每层施加建造平面内收缩型固有应变（exx/eyy < 0），
    // 基板约束抑制离开基板的挠曲并积累反力矩；各向异性 ezz 进入修正系数。
    // 切离后反力矩释放，等价残余曲率 κ>0 → 自由端 uz>0（离开 z=0 基板）。未验证；非打印精度。
    const double shrinkPlane = 0.5 * ((-m_strain.exx) + (-m_strain.eyy));
    if (!(shrinkPlane > 0.0) || !(m_heightMm > 0.0)) {
        return 0.0;
    }

    double substrateMomentCoeff = 0.0;
    double built = 0.0;
    for (int k = 0; k < m_layers.computeLayerCount; ++k) {
        built += m_layers.computeLayerMm;
        const double h = std::min(built, m_heightMm);
        // 新层收缩相对已建高度的增量曲率意图（基板将其抑制并存储）。
        const double kappaInc = 6.0 * shrinkPlane / (h * h);
        const double iFactor = h * h * h; // ~I 比例，E、宽度在释放比中约掉
        substrateMomentCoeff += kappaInc * iFactor;
    }
    const double iFinal = m_heightMm * m_heightMm * m_heightMm;
    double kappa = substrateMomentCoeff / std::max(iFinal, 1e-18);

    // 建造方向应变与平面应变不同时的各向异性修正（修正固有应变风格，试验系数，未校准）。
    const double aniso = 1.0 + 0.2 * (m_strain.ezz - m_strain.exx);
    kappa *= aniso;
    // 合并层越粗，离散偏软：敏感性可见，但不冒充精度。
    kappa *= 1.0 / (1.0 + 0.02 * static_cast<double>(m_layers.mergeDeviceLayers - 1));
    return kappa;
}

DisplacementField LayeredInherentStrainSolver::sampleField(SolvePhase phase, double kappa,
                                                           double axial) const {
    DisplacementField field;
    field.phase = phase;
    field.probes.reserve(static_cast<std::size_t>(m_probeCount));
    for (int i = 0; i < m_probeCount; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(m_probeCount - 1);
        const double x = t * m_lengthMm;
        ProbeDisplacement p;
        p.position = {x, 0.5 * m_widthMm, m_heightMm};
        if (phase == SolvePhase::Build) {
            // 建造态：基板约束，法向位移被抑制；仅保留微小平面内收缩痕迹供区分相位。
            p.displacement = {axial * x * 0.05, 0.0, 0.0};
        } else {
            // 释放后：均匀曲率近似 uz = κ x^2 / 2，根部转角为 0。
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
    // 对照基线：均匀三轴缩放。不是交付方法，不得代替等效残应变 + 释放步。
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
