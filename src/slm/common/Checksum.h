#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace steplens::slm {

// 文件内容校验和（十六进制）。脚手架用 FNV-1a 64，不冒称密码学哈希。
[[nodiscard]] std::optional<std::string> checksumFile(const std::filesystem::path& path);

} // namespace steplens::slm
