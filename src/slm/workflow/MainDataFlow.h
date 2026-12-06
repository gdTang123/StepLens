#pragma once

#include "slm/common/TaskSession.h"
#include "slm/deform/DeformPrediction.h"
#include "slm/export/AsciiStlWriter.h"
#include "slm/export/TaskPack.h"
#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutPlan.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/slice/SlicePreview.h"
#include "slm/support/SupportPlan.h"

#include <TopoDS_Shape.hxx>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace steplens::slm::workflow {

enum class FlowStage : std::uint8_t {
    FirstLayout = 0,
    FirstSupport = 1,
    DeformBuild = 2,
    DeformRelease = 3, // 单独释放步，不得用建造态冒充
    CompensationInvert = 4,
    SecondLayoutSupportCheck = 5,
    SecondEditableAdjust = 6, // 可编辑调整，非全自动重生成
    SlicePreview = 7,
    TaskPackReady = 8,
    // 方案 K：α 成功后、第二遍前的过程中间 BREP 另存/重载（非上机 BREP）。
    MidCompensationBrep = 9,
};

struct FlowStepRecord {
    FlowStage stage = FlowStage::FirstLayout;
    bool ok = false;
    std::string note;
};

// 已打开 STEP/IGES 的毫米 AABB + 可选成形板系形体拷贝（先拷贝再变换）。
// 有形体时切片走 B-Rep 水平截面；不是真实网格两遍贯通；不闭合 LOCK-ARCH 第 1/第 3 项。
struct OpenedAabbFlowConfig {
    layout::LocalAabbMm localBoxMm;
    layout::RigidPoseMm pose;
    TopoDS_Shape placedShapeMm; // 可空；非空则 opened 切片不再用第二遍 AABB 矩形层
    std::string partId;
    std::filesystem::path sourcePath;
    std::string openFormat;
    std::string checksum;
    std::string rotationLimitNote = "world-aabb-only;explicit-pose;no-silent-yaw-from-general-assembly-trsf";
    // 过程中间 BREP 目录（测例/调用方显式注入；空则方案 L 在 persist 内自动解析）。非上机 BREP。
    std::filesystem::path midProcessDirectory;
};

// 主数据流贯通编排（WP-INT）。只调各包已公布契约；成果未验证；非上机；非建造包。
// 均匀三轴缩放只作对照，不进入主路径交付。
class MainDataFlow {
public:
    void reset();

    // 合成夹具默认配置（固定位姿盒体 + 悬臂预测）。切片仍走 AABB 矩形层。
    void configureDefaultSyntheticFixture();

    // 真实已打开文档 AABB（毫米）+ 显式刚体位姿 + 可选毫米形体拷贝；零件 id 不得为 first-pass-fixture。
    void configureFromOpenedAabbMm(OpenedAabbFlowConfig config);

    // 测试闸门注入（非 GUI）。
    void setSecondPassEnvelopeOverflowForTest(bool enabled);
    void setSecondPassInterferenceForTest(bool enabled);
    void setSecondPassLocalBoxFailForTest(bool enabled);
    void setSliceEmptyLayerForTest(bool enabled);
    // 强制 opened 补偿 Solid 切片拷贝失败（禁止静默退回打开件）。
    void setForceCompensationSliceCopyFailForTest(bool enabled);
    // 切片入口再清空补偿 Solid（第二遍仍可用；测「无 Solid 闭门」，不得退回打开件）。
    void setForceMissingCompensationSolidAtSliceForTest(bool enabled);

    // 方案 K：过程中间 BREP 目录（也可经 OpenedAabbFlowConfig.midProcessDirectory 注入）。
    // 方案 L：未显式注入时由 persist 自动解析 temp/.../mid-brep-process/<identity>；显式非空不覆盖。
    void setMidProcessDirectory(std::filesystem::path directory);
    [[nodiscard]] const std::filesystem::path& midProcessDirectory() const noexcept;
    void setForceMidBrepWriteFailForTest(bool enabled);
    void setForceMidBrepReloadFailForTest(bool enabled);
    void setForceMidBrepReloadNonSolidForTest(bool enabled);
    void setForceMidBrepCorruptFileBeforeReloadForTest(bool enabled);
    void setForceMidBrepSameRolePathsForTest(bool enabled);
    void setForceMidBrepWriteOriginalPathForTest(bool enabled);
    // 方案 L：强制自动解析失败（测钩）；仅空目录路径生效。
    void setForceMidBrepAutoResolveFailForTest(bool enabled);

    // 按 ARCH 第 3 节顺序跑主路径；任一闸门失败返回 false，且不得导出。
    [[nodiscard]] bool runMainPath();

    // 第二遍可编辑调整后重新校核（可编程入口，非全自动重生成、非 GUI）。
    // 须先经 secondPassSuppress / secondPassAdjust / secondPassSetGeometry 之一改过支撑；
    // 仅清测试注入不算已调整。
    [[nodiscard]] bool applySecondPassEditableAdjust();

    // 文档化 SupportPlan API 包装：标记可编程编辑后供 applySecondPassEditableAdjust 重校。
    [[nodiscard]] bool secondPassSuppress(const std::string& id);
    [[nodiscard]] bool secondPassUnsuppress(const std::string& id);
    [[nodiscard]] bool secondPassAdjust(const std::string& id, double offsetXMm, double offsetYMm,
                                        double sectionXMm, double sectionYMm);
    [[nodiscard]] bool secondPassSetGeometry(const std::string& id, layout::LocalAabbMm box,
                                             layout::RigidPoseMm pose);

    // 在主路径闸门通过后继续切片与任务包准备（用于「先失败再调整」测试）。
    [[nodiscard]] bool continueAfterSecondPassOk();

    [[nodiscard]] const std::vector<FlowStepRecord>& records() const noexcept;
    [[nodiscard]] bool releaseWasSeparateStep() const noexcept;
    [[nodiscard]] bool uniformScaleEnteredDelivery() const noexcept;
    [[nodiscard]] bool mayExport() const noexcept;
    [[nodiscard]] bool hasStage(FlowStage stage, bool requireOk) const noexcept;
    [[nodiscard]] bool openedAabbSourceConfigured() const noexcept;
    [[nodiscard]] bool openedShapeConfigured() const noexcept;
    [[nodiscard]] layout::PlacedPart configuredFirstPassPart() const;

    // 只读第二遍支撑计划（供测例观察放样体面接触，非 GUI）。
    [[nodiscard]] const support::SupportPlan& secondPassSupportPlan() const noexcept;

    // 只读切片结果，供无头测例观察。不做 GUI 切片面板。
    [[nodiscard]] const slice::SlicePreview& slicePreview() const noexcept;

    // 只读第二遍已持有补偿 Solid（板系）；测例对照打开件截面可区分性。
    [[nodiscard]] bool hasCompensationSolidMm() const noexcept;
    [[nodiscard]] const TopoDS_Shape& compensationSolidMm() const noexcept;
    // 方案 K：中段写出前内存构体对照拷贝（不得驱动第二遍）；仅测例可区分「未走重载」。
    [[nodiscard]] bool hasCompensationSolidMemoryCopyMm() const noexcept;
    [[nodiscard]] const TopoDS_Shape& compensationSolidMemoryCopyMm() const noexcept;
    [[nodiscard]] bool midBrepReloadedCompensation() const noexcept;

    [[nodiscard]] std::string serializeTrace() const;
    [[nodiscard]] std::vector<std::uint8_t> serializeFirstPassSourceSummary() const;

    // 经会话另存任务包目录；失败不得写出目标文件，不覆盖原件。
    [[nodiscard]] SaveOutcome saveTaskPackDirectory(const TaskSession& session,
                                                    const std::filesystem::path& directory) const;

    // 旁路：第一遍来源摘要（非任务包角色 STL），不得写到原件路径。
    [[nodiscard]] SaveOutcome saveFirstPassSourceSummaryAs(const TaskSession& session,
                                                           const std::filesystem::path& target) const;

private:
    void record(FlowStage stage, bool ok, std::string note);
    [[nodiscard]] layout::PlacedPart makeFirstPassPart() const;
    [[nodiscard]] layout::PlacedPart makeSecondPassPart();
    // 合成/对照：取反点放样网格。opened 成功交付不得走此路径。
    [[nodiscard]] std::vector<export_::StlTriangle> makeCompensationLoftTriangles() const;
    // regenerateSupports=false：保留已编辑支撑，只重放校核（可编辑调整路径）。
    [[nodiscard]] bool runSecondPassChecks(bool regenerateSupports = true);
    [[nodiscard]] bool runSliceAndPack();
    // 方案 K：写出过程中间 BREP 并重载补偿驱动；失败闭合，禁止内存回退。
    // 方案 L：空过程目录时先自动解析合法目录，再走 K。
    [[nodiscard]] bool persistAndReloadMidCompensationBrep();
    // 方案 L：仅当 m_midProcessDirectory 为空时解析；失败返回 false 且 why 供 failClosed。
    [[nodiscard]] bool autoResolveMidProcessDirectoryIfEmpty(std::string& failWhy);
    void prepareTaskPackRoles();
    [[nodiscard]] static std::string mapSecondPassGateMarkers(bool layoutOk, bool supportOk,
                                                              EnvelopeVerdict layoutVerdict,
                                                              EnvelopeVerdict supportVerdict,
                                                              const std::string& supportMessage);

    layout::LayoutPlan m_layout1;
    support::SupportPlan m_support1;
    deform::DeformPrediction m_deform;
    layout::LayoutPlan m_layout2;
    support::SupportPlan m_support2;
    slice::SlicePreview m_slice;
    export_::TaskPack m_pack;

    std::vector<FlowStepRecord> m_records;
    bool m_releaseWasSeparate = false;
    bool m_uniformScaleInDelivery = false;
    bool m_mayExport = false;
    bool m_secondPassOk = false;
    bool m_compensationSolidContact = false;
    TopoDS_Shape m_compensationSolidMm;           // opened 交付：板系取反 Solid（第二遍驱动=中段重载体）
    TopoDS_Shape m_compensationSolidMemoryCopyMm; // 仅对照；不得驱动 E/J/PACK
    bool m_midBrepReloaded = false;

    bool m_forceSecondEnvelopeFail = false;
    bool m_forceSecondInterference = false;
    bool m_forceSecondLocalBoxFail = false;
    bool m_forceSliceEmpty = false;
    bool m_forceCompensationSliceCopyFail = false;
    bool m_forceMissingCompensationAtSlice = false;
    bool m_forceMidBrepWriteFail = false;
    bool m_forceMidBrepReloadFail = false;
    bool m_forceMidBrepReloadNonSolid = false;
    bool m_forceMidBrepCorruptBeforeReload = false;
    bool m_forceMidBrepSameRolePaths = false;
    bool m_forceMidBrepWriteOriginalPath = false;
    bool m_forceMidBrepAutoResolveFail = false;
    bool m_midProcessDirectoryAutoResolved = false;
    bool m_slicedCompensationSolid = false;
    bool m_secondPassLocalBoxFailed = false;
    bool m_secondPassProgrammaticEdit = false;
    layout::LocalAabbMm m_secondPassSupportSizingBox{{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
    std::string m_secondPassLocalBoxFailNote;

    bool m_openedSource = false;
    layout::LocalAabbMm m_localBox{{0.0, 0.0, 0.0}, {40.0, 4.0, 4.0}};
    layout::RigidPoseMm m_pose{{10.0, 10.0, 5.0}, 0.0};
    TopoDS_Shape m_placedShapeMm;
    std::string m_partId = "first-pass-fixture";
    std::filesystem::path m_sourcePath;
    std::filesystem::path m_midProcessDirectory;
    std::string m_sourceFormat;
    std::string m_sourceChecksum;
    std::string m_rotationLimitNote;

    double m_partSx = 40.0;
    double m_partSy = 4.0;
    double m_partSz = 4.0;
    double m_partTz = 5.0;
};

} // namespace steplens::slm::workflow
