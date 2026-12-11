#pragma once

#include "slm/deform/DeformTypes.h"

#include <TopoDS_Shape.hxx>

#include <cstddef>
#include <string>
#include <vector>

namespace steplens::slm::deform {

// 自研分层线弹性简化求解（悬臂对照 + 基板约束）。可选开源 FEM 适配层见 backend/，本包未集成外部求解器。
// opened 路径：自研分层弹簧/桁架网，建造态按层出生与释放态分两次由边刚度+固有应变解节点自由度。
// 成果未验证；不是已校准精度；第一闸不使用 0.5 mm。
class LayeredInherentStrainSolver {
public:
    // 悬臂沿 X，建造方向 +Z，基板在 z=0；根部 x=0 约束。合成/对照入口。
    void configureCantilever(double lengthMm, double widthMm, double heightMm, int mergeDeviceLayers,
                             int probeCountAlongLength);

    // opened 交付入口：已摆放毫米工艺拷贝（先拷贝再持有）。截面感知 + 自研分层网格拓扑。
    // 仅建成网格时不得置 realMeshTwoPassMin；须待网格自由度求解成功。
    // 失败时返回 false，rejectReason 含 shape-section-empty / shape-section-failed /
    // mesh-build-failed 与 not-aabb-size-fallback。
    [[nodiscard]] bool configureFromPlacedShapeMm(const TopoDS_Shape& placedShapeMm, int mergeDeviceLayers,
                                                  int probeCountAlongLength, std::string* rejectReason);

    void clearPlacedShape();

    [[nodiscard]] bool shapeAware() const noexcept;
    // 建造态与释放态位移均已由网格边/节点自由度解出时为 true。
    // 网格建成、悬臂回退或任一遍求解失败时为 false，不得写 real-mesh-two-pass-min。
    [[nodiscard]] bool realMeshTwoPassMin() const noexcept;
    [[nodiscard]] bool meshDofBuildSolved() const noexcept;
    [[nodiscard]] bool meshDofReleaseSolved() const noexcept;
    [[nodiscard]] const std::string& lastRejectReason() const noexcept;

    void setInherentStrain(InherentStrain strain);
    [[nodiscard]] const InherentStrain& inherentStrain() const noexcept;
    [[nodiscard]] const LayerSchedule& layerSchedule() const noexcept;

    // 建造态：按层出生激活节点/边，新生边施固有应变，基板（最底层）三向固定，累加位移。
    // 网格求解失败则回退悬臂采样，且不得置正向 real-mesh 标记。
    [[nodiscard]] DisplacementField solveBuildState();

    // 单独释放步：同一拓扑与已装配固有应变，去掉基板，只固定局部 x 最小一侧根部节点。
    // 不得与建造态混为同一次调用。失败回退悬臂采样并清除正向标记。
    [[nodiscard]] DisplacementField solveReleaseStep();

    // 均匀三轴缩放对照（不是交付方法）。
    [[nodiscard]] UniformScaleBaseline uniformTriaxialScaleBaseline(double scale) const;

    // 释放位移：网格两遍成功时对已解节点场插值；否则悬臂闭式（忽略 y/z）。
    [[nodiscard]] Vec3Mm evaluateReleaseDisplacementLocal(double xLocalMm, double yLocalMm,
                                                          double zLocalMm) const;

    // 始终用悬臂闭式（对照/测例）；不消费网格场。
    [[nodiscard]] Vec3Mm evaluateCantileverReleaseDisplacementLocal(double xLocalMm, double yLocalMm,
                                                                    double zLocalMm) const;

    // 分层真实水平截面取反 → 可持有 Solid（局部悬臂系）。失败时空形 + rejectReason。
    [[nodiscard]] TopoDS_Shape buildLayeredSectionInverseSolidMm(std::string* rejectReason) const;

    [[nodiscard]] double lengthMm() const noexcept;
    [[nodiscard]] double heightMm() const noexcept;
    [[nodiscard]] double originXMm() const noexcept;
    [[nodiscard]] double originYMm() const noexcept;
    [[nodiscard]] double originZMm() const noexcept;
    [[nodiscard]] std::size_t meshNodeCount() const noexcept;
    [[nodiscard]] std::size_t meshEdgeCount() const noexcept;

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

    // 自研分层网格：每层同序截面采样点 + 环边/柱边/斜撑，建造/释放共用拓扑。
    struct MeshNode {
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
        int layer = 0;
        int ring = 0;
    };

    struct MeshEdge {
        int a = 0;
        int b = 0;
    };

    [[nodiscard]] double releaseCurvaturePerMm() const;
    [[nodiscard]] DisplacementField sampleField(SolvePhase phase, double kappa, double axial) const;
    [[nodiscard]] bool rebuildShapeLayerProps(std::string* rejectReason);
    [[nodiscard]] bool rebuildLayeredProcessMesh(std::string* rejectReason);
    void clearProcessMesh();
    void clearMeshSolveState();
    void refreshRealMeshTwoPassFlag();

    // 边轴向刚度 (EA/L)nn^T 与固有应变等效节点力装配后，稠密高斯消元（带主元）求解。
    [[nodiscard]] bool solveMeshBuildAccumulated(std::vector<Vec3Mm>* uOut);
    [[nodiscard]] bool solveMeshRelease(std::vector<Vec3Mm>* uOut);
    [[nodiscard]] bool assembleAndSolveTruss(const std::vector<char>& nodeActive,
                                             const std::vector<char>& edgeHasStrain,
                                             const std::vector<char>& nodeFixed,
                                             std::vector<double>* uDofOut) const;
    [[nodiscard]] Vec3Mm interpolateMeshDisplacement(const std::vector<Vec3Mm>& field, double xLocalMm,
                                                     double yLocalMm, double zLocalMm) const;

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
    bool m_meshDofBuildSolved = false;
    bool m_meshDofReleaseSolved = false;
    TopoDS_Shape m_placedShapeMm;
    std::vector<LayerSectionProps> m_layerProps;
    std::vector<ProbeStation> m_probeStations;
    std::vector<MeshNode> m_meshNodes;
    std::vector<MeshEdge> m_meshEdges;
    std::vector<Vec3Mm> m_meshBuildU;
    std::vector<Vec3Mm> m_meshReleaseU;
    int m_meshRingCount = 0;
    int m_meshLayerCount = 0;
    std::string m_lastRejectReason;
};

} // namespace steplens::slm::deform
