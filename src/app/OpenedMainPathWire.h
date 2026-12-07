#pragma once

#include "model/DocumentModel.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace steplens::app {

// 产品 opened 薄接线结果（方案 M）。过程中间 BREP ≠ 上机 BREP。
// 即使跑通也不得把 LOCK-ARCH 第 1/第 3 项写成已无条件闭合；不得把 AABB 绑定当中段绿。
struct OpenedMainPathWireOutcome {
    bool skippedNoPlacedShape = false;
    bool configured = false;
    bool ran = false;
    bool ok = false;
    bool mayExport = false;
    bool midBrepReloadedCompensation = false;
    bool uniformScaleEnteredDelivery = false;
    std::filesystem::path midProcessDirectory;
    std::string trace;
};

// 打开成功且已能得到非空工艺形体拷贝后：组 OpenedAabbFlowConfig（默认不注入
// midProcessDirectory，走已锁方案 L）→ configureFromOpenedAabbMm → runMainPath。
// 仅 AABB / 无形体拷贝时跳过主路径，不得宣称中段贯通。
[[nodiscard]] OpenedMainPathWireOutcome
runOpenedMainPathAfterShapeReady(const model::DocumentModel& document, std::optional<model::NodeId> nodeId,
                                 const std::filesystem::path& sourcePath, std::string_view openFormat);

} // namespace steplens::app
