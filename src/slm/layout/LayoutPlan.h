#pragma once

#include "slm/common/TaskSession.h"
#include "slm/layout/LayoutCheck.h"
#include "slm/layout/LayoutTypes.h"

#include <cstddef>
#include <string>
#include <vector>

namespace steplens::slm::layout {

// 第一期排版计划：人工定向与放置 + 校核。不含自动密排，不宣称可上机。
class LayoutPlan {
public:
    [[nodiscard]] static constexpr const char* deviceId() noexcept {
        return ProcessWindowRecord::device();
    }

    void clear();
    [[nodiscard]] std::size_t partCount() const noexcept;
    [[nodiscard]] const std::vector<PlacedPart>& parts() const noexcept;

    // 加入一件人工放置的零件（局部盒体 + 成形板刚体位姿）。
    void placePart(PlacedPart part);

    [[nodiscard]] LayoutCheckResult check() const;

    // 序列化为可另存的字节（文本记录）。失败时不得导出。
    [[nodiscard]] std::vector<std::uint8_t> serializeForSave() const;

    // 经任务会话另存；检查失败或原件保护失败时返回非 Ok。
    [[nodiscard]] SaveOutcome saveCheckedResultAs(const TaskSession& session,
                                                  const std::filesystem::path& target) const;

private:
    std::vector<PlacedPart> m_parts;
};

} // namespace steplens::slm::layout
