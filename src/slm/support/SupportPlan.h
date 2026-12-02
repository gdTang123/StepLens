#pragma once

#include "slm/common/TaskSession.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/support/SupportCheck.h"
#include "slm/support/SupportTypes.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace steplens::slm::support {

// 第一期自动支撑计划：规则棱柱生成 / 抑制 / 局部调整 + 校核另存。
// 不含全自动重生成、不含 GUI、不宣称 BuildStar 已识别支撑角色。
class SupportPlan {
public:
    [[nodiscard]] static constexpr const char* deviceId() noexcept {
        return ProcessWindowRecord::device();
    }

    void clear();

    // 绑定已定向、已放置的夹具零件（只读几何，不改原件）。
    void setFixturePart(layout::PlacedPart part);
    [[nodiscard]] const std::optional<layout::PlacedPart>& fixturePart() const noexcept;

    // 在夹具底面 z>0 时生成至少一组可编辑支撑棱柱（底板 z=0 → 零件底面）。
    // 返回生成条数；底面不抬离成形板时返回 0。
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
    std::optional<layout::PlacedPart> m_part;
    std::vector<SupportDefinition> m_supports;
    std::size_t m_nextId = 1;
};

} // namespace steplens::slm::support
