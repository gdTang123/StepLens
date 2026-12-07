#pragma once

#include "model/DocumentModel.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace steplens::app {

// 产品 opened 薄接线可选注入（方案 N）。默认不注入任务包目录。
// 显式非空优先于自动解析；不得用自动目录覆盖已注入目录。不新做 GUI 选目录。
struct OpenedMainPathWireOptions {
    std::filesystem::path taskPackDirectory;
    // 测钩：强制任务包目录自动解析失败（仅空目录路径生效）。
    bool forceTaskPackDirAutoResolveFailForTest = false;
    // 测钩：构造 mayExport==false（方案 E 超包络失败闭合）。
    bool forceSecondPassEnvelopeOverflowForTest = false;
};

// 产品 opened 薄接线结果（方案 M/N）。过程中间 BREP ≠ 上机 BREP。
// 即使跑通也不得把 LOCK-ARCH 第 1/第 3 项写成已无条件闭合；不得把 AABB 绑定当中段绿。
// mayExport==true ≠ 已落盘；taskPackSaved 才表示任务包写出成功。
struct OpenedMainPathWireOutcome {
    bool skippedNoPlacedShape = false;
    bool configured = false;
    bool ran = false;
    bool ok = false;
    bool mayExport = false;
    bool taskPackSaved = false;
    bool midBrepReloadedCompensation = false;
    bool uniformScaleEnteredDelivery = false;
    std::filesystem::path midProcessDirectory;
    std::filesystem::path taskPackDirectory;
    std::string trace;
};

// 打开成功且已能得到非空工艺形体拷贝后：组 OpenedAabbFlowConfig（默认不注入
// midProcessDirectory，走已锁方案 L）→ configureFromOpenedAabbMm → runMainPath。
// 方案 N：runMainPath 返回后、局部 MainDataFlow 销毁前，当且仅当 mayExport==true
// 时解析任务包目录并调用 saveTaskPackDirectory（默认 temp/.../task-pack/<identity>）。
// 仅 AABB / 无形体拷贝时跳过主路径，不得宣称中段贯通或任务包成功。
[[nodiscard]] OpenedMainPathWireOutcome
runOpenedMainPathAfterShapeReady(const model::DocumentModel& document, std::optional<model::NodeId> nodeId,
                                 const std::filesystem::path& sourcePath, std::string_view openFormat,
                                 const OpenedMainPathWireOptions& options = {});

} // namespace steplens::app
