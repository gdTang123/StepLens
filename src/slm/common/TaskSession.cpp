#include "slm/common/TaskSession.h"

#include "slm/common/Checksum.h"

#include <fstream>
#include <system_error>

namespace steplens::slm {
namespace {

bool sameFilePath(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code ec;
    const auto ra = std::filesystem::weakly_canonical(a, ec);
    if (ec) {
        return a.lexically_normal() == b.lexically_normal();
    }
    const auto rb = std::filesystem::weakly_canonical(b, ec);
    if (ec) {
        return ra.lexically_normal() == b.lexically_normal();
    }
    return ra == rb;
}

} // namespace

TaskSession::TaskSession(OriginalPartRef original, ProcessWindowRecord window)
    : m_original(std::move(original)), m_window(std::move(window)) {}

std::optional<TaskSession> TaskSession::openOriginal(const std::filesystem::path& path,
                                                     std::string_view openFormat) {
    if (!std::filesystem::is_regular_file(path)) {
        return std::nullopt;
    }
    const auto checksum = checksumFile(path);
    if (!checksum.has_value()) {
        return std::nullopt;
    }
    OriginalPartRef ref;
    ref.path = path;
    ref.checksum = *checksum;
    ref.openFormat = std::string(openFormat);
    return TaskSession(std::move(ref), ProcessWindowRecord{});
}

const OriginalPartRef& TaskSession::original() const noexcept {
    return m_original;
}

ProcessWindowRecord& TaskSession::processWindow() noexcept {
    return m_window;
}

const ProcessWindowRecord& TaskSession::processWindow() const noexcept {
    return m_window;
}

bool TaskSession::originalUnchanged() const {
    if (!std::filesystem::is_regular_file(m_original.path)) {
        return false;
    }
    const auto now = checksumFile(m_original.path);
    return now.has_value() && *now == m_original.checksum;
}

SaveOutcome TaskSession::saveProcessResultAs(const std::filesystem::path& target,
                                             const std::vector<std::uint8_t>& bytes) const {
    SaveOutcome outcome;
    if (sameFilePath(target, m_original.path)) {
        outcome.reason = SaveRejectReason::TargetIsOriginalPath;
        return outcome;
    }
    if (!std::filesystem::is_regular_file(m_original.path)) {
        outcome.reason = SaveRejectReason::OriginalMissing;
        return outcome;
    }
    if (!originalUnchanged()) {
        outcome.reason = SaveRejectReason::OriginalChecksumChanged;
        return outcome;
    }
    {
        std::error_code ec;
        const auto parent = target.parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, ec);
            if (ec) {
                outcome.reason = SaveRejectReason::IoFailure;
                return outcome;
            }
        }
    }
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out) {
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }
    if (!bytes.empty()) {
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    if (!out) {
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }
    if (!originalUnchanged()) {
        outcome.reason = SaveRejectReason::OriginalChecksumChanged;
        return outcome;
    }
    outcome.reason = SaveRejectReason::Ok;
    outcome.writtenPath = target;
    return outcome;
}

} // namespace steplens::slm
