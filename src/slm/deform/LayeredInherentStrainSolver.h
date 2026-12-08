#pragma once

#include "slm/deform/DeformTypes.h"

#include <TopoDS_Shape.hxx>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace steplens::slm::deform {

// 自研分层线弹性简化求解（悬臂 + 基板约束）。可选开源 FEM 适配层见 backend/，本包未集成外部求解器。
// opened 路径可建自研分层网格：建造态/释放态同一拓扑两遍节点自由度；未验证；非已校准；非外置 FEM。
// 成果未验证；不是已校准精度；第一闸不使用 0.5 mm。
class LayeredInherentStrainSolver {
public:
    // 悬臂沿 X，建造方向 +Z，基板在 z=0；根部 x=0 约束。合成/对照入口。
    void configureCantilever(double lengthMm, double widthMm, double heightMm, int mergeDeviceLayers,
                             int probeCountAlongLength);

    // opened 交付入口：已摆放毫米工艺拷贝（先拷贝再持有）。截面感知 + 自研分层网格两遍（非 FEM）。
    // 失败时返回 false，rejectReason 含 shape-section-empty / shape-section-failed /
    // mesh-build-failed 与 not-aabb-size-fallback。
    [[nodiscard]] bool configureFromPlacedShapeMm(const TopoDS_Shape& placedShapeMm, int mergeDeviceLayers,
                                                  int probeCountAlongLength, std::string* rejectReason);

    void clearPlacedShape();

    [[nodiscard]] bool shapeAware() const noexcept;
    // 已摆放工艺拷贝上建成同一拓扑分层网格，且建造/释放由节点自由度驱动时为 true。
    // 悬臂公式回退或网格失败时为 false，不得写 real-mesh-two-pass-min。
    [[nodiscard]] bool realMeshTwoPassMin() const noexcept;
    [[nodiscard]] const std::string& lastRejectReason() const noexcept;

    void setInherentStrain(InherentStrain strain);
    [[nodiscard]] const InherentStrain& inherentStrain() const noexcept;
    [[nodiscard]] const LayerSchedule& layerSchedule() const noexcept;

    // 建造态：按层施加收缩型等效应变并在基板约束下做静力平衡。uz 在基板约束下保持约 0。
    // shape-aware 成功路径：写同一拓扑网格节点自由度（非仅探针线）。
    [[nodiscard]] DisplacementField solveBuildState() const;

    // 单独释放步：切离基板后求解。不得与建造态混为同一次调用。
    // shape-aware 成功路径：同一网格拓扑第二遍节点自由度。
    [[nodiscard]] DisplacementField solveReleaseStep() const;

    // 均匀三轴缩放对照（不是交付方法）。
    [[nodiscard]] UniformScaleBaseline uniformTriaxialScaleBaseline(double scale) const;

    // 只求值已配置释放场（与网格/悬臂场同构、局部悬臂系）；不重跑按层静力。
    [[nodiscard]] Vec3Mm evaluateReleaseDisplacementLocal(double xLocalMm, double yLocalMm,
                                                          double zLocalMm) const;

    // 分层真实水平截面取反 → 可持有 Solid（局部悬臂系）。失败时空形 + rejectReason。
    [[nodiscard]] TopoDS_Shape buildLayeredSectionInverseSolidMm(std::string* rejectReason) const;

    [[nodiscard]] double lengthMm() const noexcept;
    [[nodiscard]] double heightMm() const noexcept;
    [[nodiscard]] double originXMm() const noexcept;
    [[nodiscard]] double originYMm() const noexcept;
    [[nodiscard]] double originZMm() const noexcept;
    [[nodiscard]] std::size_t meshNodeCount() const noexcept;

private:
    struct LayerSectionProps {
        double areaMm2 = 0.0;
        double aabbRectAreaMm2 = 0.0;
        double centroidX = 0.0;
        double centroidY = 0.0;
        double zMid = 0.0;
        bool valid = false;
    };

    struct ProbeStation {
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
    };

    // 自研分层网格：每层同序截面采样点 + 层间柱边，建造/释放共用拓扑。
    struct MeshNode {
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
        int layer = 0;
        int ring = 0;
    };

    [[nodiscard]] double releaseCurvaturePerMm() const;
    [[nodiscard]] DisplacementField sampleField(SolvePhase phase, double kappa, double axial) const;
    [[nodiscard]] DisplacementField sampleMeshField(SolvePhase phase, double kappa, double axial) const;
    [[nodiscard]] bool rebuildShapeLayerProps(std::string* rejectReason);
    [[nodiscard]] bool rebuildLayeredProcessMesh(std::string* rejectReason);
    void clearProcessMesh();

    double m_lengthMm = 40.0;
    double m_widthMm = 4.0;
    double m_heightMm = 4.0;
    double m_originX = 0.0;
    double m_originY = 0.0;
    double m_originZ = 0.0;
    int m_probeCount = 9;
    InherentStrain m_strain{};
    LayerSchedule m_layers{};

    bool m_shapeAware = false;
    bool m_realMeshTwoPassMin = false;
    TopoDS_Shape m_placedShapeMm;
    std::vector<LayerSectionProps> m_layerProps;
    std::vector<ProbeStation> m_probeStations;
    std::vector<MeshNode> m_meshNodes;
    std::vector<std::pair<int, int>> m_meshEdges;
    int m_meshRingCount = 0;
    int m_meshLayerCount = 0;
    std::string m_lastRejectReason;
};

} // namespace steplens::slm::deform
