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

    // 在夹具底面 z>0 时生成至少一组可编辑支撑棱柱（底板 z=0 → 零件底面）。
    // 有形体：按局部足迹 40% + 零件偏航面接触；无形体：世界 AABB 40% 偏航 0（合成对照）。
    // 返回生成条数；底面不抬离或底面不可接触时返回 0。
    [[nodiscard]] std::size_t generateEditableSupports();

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

    std::optional<layout::PlacedPart> m_part;
    TopoDS_Shape m_placedShapeMm;
    bool m_loftBodyContact = false;
    bool m_rejectedNonPlanarBottom = false;
    std::vector<SupportDefinition> m_supports;
    std::size_t m_nextId = 1;
};

} // namespace steplens::slm::support
