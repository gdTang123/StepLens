#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace steplens::slm::workflow {

// 方案 N：任务包目录解析结果（非上机；落盘成功 ≠ 产品验收）。
// 自动路径：temp_directory_path()/StepLens/task-pack/<identity>；绝对不得复用 mid-brep-process。
struct TaskPackDirectoryResolveOutcome {
    bool ok = false;
    bool autoResolved = false;
    bool usedExplicit = false;
    std::filesystem::path directory;
    std::string failMarker;
};

// 显式非空优先，不得被自动解析覆盖。forceAutoResolveFailForTest 仅对空目录路径生效。
[[nodiscard]] TaskPackDirectoryResolveOutcome
resolveTaskPackDirectory(const std::filesystem::path& explicitOrEmpty,
                         const std::filesystem::path& sourcePath, std::string_view checksum,
                         std::string_view partId, std::string_view openFormat,
                         bool forceAutoResolveFailForTest = false);

} // namespace steplens::slm::workflow
