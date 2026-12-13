#pragma once

#include "slm/common/TaskSession.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/support/SupportCheck.h"
#include "slm/support/SupportTypes.h"

#include <TopoDS_Shape.hxx>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace steplens::slm::support {

// 第一期自动支撑计划：规则棱柱生成 / 抑制 / 局部调整 + 校核另存。
// 不含全自动重生成、不含 GUI、不宣称 BuildStar 已识别支撑角色。
// opened：可对已摆放毫米形体 / 中线放样体做面接触；合成对照仍走世界 AABB。
class SupportPlan {
public:
    [[nodiscard]] static constexpr const char* deviceId() noexcept {
        return ProcessWindowRecord::device();
    }

    void clear();

    // 绑定已定向、已放置的夹具零件（只读几何，不改原件）。
    void setFixturePart(layout::PlacedPart part);
    [[nodiscard]] const std::optional<layout::PlacedPart>& fixturePart() const noexcept;

    // opened：绑定已摆放毫米形体拷贝（先拷贝再变换的工艺自有形）。清空时退回 AABB 生成路径。
    void setPlacedFixtureShapeMm(TopoDS_Shape placedShapeMm);
    void clearPlacedFixtureShapeMm();
    [[nodiscard]] bool hasPlacedFixtureShapeMm() const noexcept;

    // 第二遍 opened：标记接触对象为中线放样体（非真实补偿网格）。
    void setLoftBodyContact(bool enabled) noexcept;
    [[nodiscard]] bool loftBodyContact() const noexcept;

    // 近平面底面检测失败时，generate 返回 0 且 check 拒绝导出。
    [[nodiscard]] bool lastGenerateRejectedNonPlanarBottom() const noexcept;

    // 方案 Q：最近一次 generateFromCompensationMesh 是否由补偿网格下表面驱动成功。
    [[nodiscard]] bool lastGenerateMeshDriven() const noexcept;
    // 网格化失败/无下表面三角面等：不得回退规则棱柱，check 拒绝导出。
    [[nodiscard]] bool lastGenerateMeshFailed() const noexcept;

    // 方案 R：最近一次 generateFromPlacedShape / generateEditableSupports（有形体）是否由摆放形体
    // 下表面三角面驱动成功。不得与方案 Q 的 m_meshDriven / 第二遍正向标记混用。
    [[nodiscard]] bool lastGenerateFirstPassMeshDriven() const noexcept;
    [[nodiscard]] bool lastGenerateFirstPassMeshFailed() const noexcept;

    // 在夹具底面需要支撑时生成可编辑支撑棱柱。
    // 有形体：方案 R 由已摆放形体离散下表面三角面驱动（含高于近底带的悬垂）；网格失败时可回退
    // 规则棱柱但不得写第一遍正向标记。无形体：世界 AABB 40% 偏航 0（合成对照）。
    // 注意：opened 第二遍不得走本入口冒充网格驱动；应走 generateFromCompensationMesh。
    [[nodiscard]] std::size_t generateEditableSupports();

    // 方案 Q / T：对已摆放补偿实体离散三角化，按下表面朝下三角面聚类布置可编辑棱柱。
    // 方案 T：贴板时仍布置高于底板的悬垂（簇 minZ<=0 跳过；实体底面靠近底板时贴底面簇亦跳过）。
    // 成功置 meshDriven；失败返回 0 且不回退单根 40% 规则棱柱。
    [[nodiscard]] std::size_t generateFromCompensationMesh();

    [[nodiscard]] std::size_t supportCount() const noexcept;
    [[nodiscard]] const std::vector<SupportDefinition>& supports() const noexcept;

    // 未抑制支撑进入导出集合。
    [[nodiscard]] std::vector<SupportDefinition> exportableSupports() const;

    [[nodiscard]] bool suppress(const std::string& id);
    [[nodiscard]] bool unsuppress(const std::string& id);

    // 局部调整：XY 偏移与截面尺寸变化，几何变化可测。
    [[nodiscard]] bool adjust(const std::string& id, double offsetXMm, double offsetYMm, double sectionXMm,
                              double sectionYMm);

    // 局部调整：直接改写规则棱柱局部盒与位姿（高度/位置可测）。
    [[nodiscard]] bool setGeometry(const std::string& id, layout::LocalAabbMm box, layout::RigidPoseMm pose);

    [[nodiscard]] std::optional<SupportDefinition> find(const std::string& id) const;

    [[nodiscard]] SupportCheckResult check() const;

    [[nodiscard]] std::vector<std::uint8_t> serializeForSave() const;

    // 经任务会话另存；检查失败或原件保护失败时返回非 Ok，且不得写出目标。
    [[nodiscard]] SaveOutcome saveCheckedResultAs(const TaskSession& session,
                                                  const std::filesystem::path& target) const;

private:
    [[nodiscard]] std::size_t generateFromWorldAabb();
    [[nodiscard]] std::size_t generateFromPlacedShape();
    // 由朝下三角面簇布置棱柱。allowPlateLevelPart：贴板（zmin<=0）时仍收集高于底板的悬垂。
    // 实体底面靠近底板时跳过贴着该底面的簇（避免近底短柱）；抬离底面时保留底面簇。
    // 成功返回条数；失败返回 0（由调用方决定是否回退规则棱柱 / 置失败标志）。
    // dumpClustersDiagTag 非空时（1205-108 临时）向 stderr 打印朝下簇；不改变跳过/高度。
    [[nodiscard]] std::size_t appendSupportsFromDownwardMesh(bool allowPlateLevelPart, bool* meshFailed,
                                                             const char* dumpClustersDiagTag = nullptr);

    [[nodiscard]] std::size_t appendRulePrismFromFixtureLocalBox(double heightZ);

    std::optional<layout::PlacedPart> m_part;
    TopoDS_Shape m_placedShapeMm;
    bool m_loftBodyContact = false;
    bool m_rejectedNonPlanarBottom = false;
    bool m_meshDriven = false;
    bool m_meshGenerateFailed = false;
    bool m_firstPassMeshDriven = false;
    bool m_firstPassMeshFailed = false;
    bool m_firstPassMeshAttempted = false;
    std::vector<SupportDefinition> m_supports;
    std::size_t m_nextId = 1;
};

} // namespace steplens::slm::support
