#pragma once

#include "slm/common/ProcessWindow.h"
#include "slm/common/TaskSession.h"
#include "slm/deform/DeformTypes.h"
#include "slm/deform/LayeredInherentStrainSolver.h"

#include <TopoDS_Shape.hxx>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace steplens::slm::deform {

// 任务 A：等效残应变 + 按层静力（建造态）+ 单独释放步 + 取反另存补偿体。
// 未验证；通过 A 只表示可进入实打校准，不等于已校准精度；不宣传补偿效果；第一闸不用 0.5 mm。
class DeformPrediction {
public:
    // 合成/对照：矩形悬臂尺寸入口。不得作为 opened 交付唯一入口。
    void configureCantileverFixture(double lengthMm, double widthMm, double heightMm,
                                    int mergeDeviceLayers = 10, int probeCount = 9);

    // opened 交付：已摆放毫米工艺拷贝 → 截面感知按层静力（非 FEM、非 AABB 尺寸唯一入口）。
    [[nodiscard]] bool configureFromPlacedShapeMm(const TopoDS_Shape& placedShapeMm,
                                                  int mergeDeviceLayers = 10, int probeCount = 9);

    [[nodiscard]] bool shapeAwareConfigured() const noexcept;
    // 建造+释放均已由网格自由度解出时为 true；网格仅建成或悬臂回退时为 false。
    [[nodiscard]] bool realMeshTwoPassMin() const noexcept;
    [[nodiscard]] bool meshDofBuildSolved() const noexcept;
    [[nodiscard]] bool meshDofReleaseSolved() const noexcept;
    [[nodiscard]] const std::string& lastConfigRejectReason() const noexcept;

    // 软件门试验张量（收缩型、允许各向异性）。不是已校准 FS421M+TC4 参数。
    void setTrialInherentStrain(InherentStrain strain);

    // 写入工艺窗口锁定字段，扫描/热处理仅标「待写入」。
    void bindProcessWindow(ProcessWindowRecord& window);

    [[nodiscard]] const ProcessWindowRecord* processWindow() const noexcept;
    [[nodiscard]] const LayeredInherentStrainSolver& solver() const noexcept;

    [[nodiscard]] DisplacementField runBuildState();
    // 单独入口：切撑/切离基板释放。必须与建造态区分。
    [[nodiscard]] DisplacementField runReleaseStep();

    [[nodiscard]] const std::optional<DisplacementField>& buildResult() const noexcept;
    [[nodiscard]] const std::optional<DisplacementField>& releaseResult() const noexcept;

    [[nodiscard]] UniformScaleBaseline uniformTriaxialScaleBaseline(double scale) const;

    // 对释放后位移场取反生成补偿体点集（合成/对照；opened 交付须走 Solid API）。
    [[nodiscard]] CompensationBody makeCompensationFromRelease() const;

    // opened 交付：分层真实水平截面取反构 Solid。失败返回空形；原因含 not-loft-prism-fallback。
    // 未验证补偿效果；非 FEM；非全曲面 Offset；非 loft 棱柱回退。
    [[nodiscard]] TopoDS_Shape makeCompensationSolidFromRelease(std::string* rejectReason) const;

    // 对补偿体用同一参数再预测，返回表面到名义的最大偏差（数值可逆，不是打印精度）。
    [[nodiscard]] double maxDeviationToNominalAfterCompensationReprediction() const;
    [[nodiscard]] double maxDeviationUncompensated() const;

    [[nodiscard]] std::vector<std::uint8_t> serializeCompensationAndStrainRecord() const;

    // 经任务会话另存；失败不得覆盖原件。
    [[nodiscard]] SaveOutcome saveCompensationAndRecordAs(const TaskSession& session,
                                                          const std::filesystem::path& target) const;

private:
    LayeredInherentStrainSolver m_solver;
    ProcessWindowRecord* m_window = nullptr;
    std::optional<DisplacementField> m_build;
    std::optional<DisplacementField> m_release;
};

} // namespace steplens::slm::deform
