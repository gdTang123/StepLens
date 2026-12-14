#include "slm/common/ProcessWindow.h"

namespace steplens::slm {

ProcessFieldStatus ProcessWindowRecord::scanStrategyStatus() const noexcept {
    return m_scanStrategy;
}

ProcessFieldStatus ProcessWindowRecord::heatTreatmentStatus() const noexcept {
    return m_heatTreatment;
}

bool ProcessWindowRecord::markScanStrategyAwaitingWrittenParams() {
    m_scanStrategy = ProcessFieldStatus::AwaitingSiteOrFarsoonWritten;
    return true;
}

bool ProcessWindowRecord::tryWriteInventedScanStrategy(std::string_view /*invented*/) {
    // 不发明扫描参数；任何自编字符串均拒绝。
    return false;
}

bool ProcessWindowRecord::markHeatTreatmentAwaitingWrittenParams() {
    m_heatTreatment = ProcessFieldStatus::AwaitingSiteOrFarsoonWritten;
    return true;
}

bool ProcessWindowRecord::tryWriteInventedHeatTreatment(bool /*invented*/) {
    // 是否热处理须现场/华曙书面写入；自编布尔拒绝。
    return false;
}

} // namespace steplens::slm
