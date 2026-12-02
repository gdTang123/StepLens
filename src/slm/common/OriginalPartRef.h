#pragma once

#include <filesystem>
#include <string>

namespace steplens::slm {

// 客户原件的只读引用。工艺结果不得写回该路径。
struct OriginalPartRef {
    std::filesystem::path path;
    std::string checksum;
    std::string openFormat; // 打开时所记录的格式标签，如 "step" / "iges"
};

} // namespace steplens::slm
