#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace steplens::slm {

// 扫描策略 / 热处理：只能保持未写入，或标记为待现场/华曙书面参数。禁止写入自编值。
enum class ProcessFieldStatus : std::uint8_t {
    Unwritten = 0,
    AwaitingSiteOrFarsoonWritten = 1,
};

class ProcessWindowRecord {
public:
    [[nodiscard]] static constexpr double layerThicknessMm() noexcept {
        return 0.06;
    }
    [[nodiscard]] static constexpr const char* material() noexcept {
        return "TC4";
    }
    [[nodiscard]] static constexpr const char* device() noexcept {
        return "FS421M";
    }

    [[nodiscard]] ProcessFieldStatus scanStrategyStatus() const noexcept;
    [[nodiscard]] ProcessFieldStatus heatTreatmentStatus() const noexcept;

    // 仅允许标记为「待书面写入」；任何自编扫描策略字符串一律拒绝。
    [[nodiscard]] bool markScanStrategyAwaitingWrittenParams();
    [[nodiscard]] bool tryWriteInventedScanStrategy(std::string_view invented);

    // 仅允许标记为「待书面写入」；任何自编热处理布尔一律拒绝。
    [[nodiscard]] bool markHeatTreatmentAwaitingWrittenParams();
    [[nodiscard]] bool tryWriteInventedHeatTreatment(bool invented);

private:
    ProcessFieldStatus m_scanStrategy = ProcessFieldStatus::Unwritten;
    ProcessFieldStatus m_heatTreatment = ProcessFieldStatus::Unwritten;
};

} // namespace steplens::slm
