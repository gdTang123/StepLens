#pragma once

#include "slm/common/OriginalPartRef.h"
#include "slm/common/ProcessWindow.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace steplens::slm {

enum class SaveRejectReason : std::uint8_t {
    Ok = 0,
    TargetIsOriginalPath = 1,
    OriginalMissing = 2,
    OriginalChecksumChanged = 3,
    IoFailure = 4,
};

struct SaveOutcome {
    SaveRejectReason reason = SaveRejectReason::IoFailure;
    std::filesystem::path writtenPath;
};

// 任务会话：持有原件只读引用与工艺窗口记录。工艺结果只能另存。
class TaskSession {
public:
    [[nodiscard]] static std::optional<TaskSession> openOriginal(const std::filesystem::path& path,
                                                                 std::string_view openFormat);

    [[nodiscard]] const OriginalPartRef& original() const noexcept;
    [[nodiscard]] ProcessWindowRecord& processWindow() noexcept;
    [[nodiscard]] const ProcessWindowRecord& processWindow() const noexcept;

    // 另存工艺结果。禁止以原件路径为写出目标；写出前校验原件仍在且校验和不变。
    [[nodiscard]] SaveOutcome saveProcessResultAs(const std::filesystem::path& target,
                                                  const std::vector<std::uint8_t>& bytes) const;

    // 仅检查原件是否仍与打开时一致（不写出）。
    [[nodiscard]] bool originalUnchanged() const;

private:
    TaskSession(OriginalPartRef original, ProcessWindowRecord window);

    OriginalPartRef m_original;
    ProcessWindowRecord m_window;
};

} // namespace steplens::slm
