#include "slm/workflow/TaskPackDirResolve.h"

#include <cstdint>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>

namespace steplens::slm::workflow {
namespace {

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

bool sameFilesystemPath(const std::filesystem::path& a, const std::filesystem::path& b) {
    if (a.empty() || b.empty()) {
        return false;
    }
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

// 与方案 L 同类：打开件身份 → 稳定安全路径段（FNV-1a 64 十六进制）。
std::string taskPackIdentitySegment(const std::string& material) {
    if (material.empty()) {
        return {};
    }
    std::uint64_t hash = 14695981039346656037ull;
    constexpr std::uint64_t kPrime = 1099511628211ull;
    for (unsigned char ch : material) {
        hash ^= ch;
        hash *= kPrime;
    }
    std::ostringstream out;
    out << std::hex << std::nouppercase << std::setfill('0') << std::setw(16) << hash;
    return out.str();
}

std::string normalizeSourcePathKey(const std::filesystem::path& sourcePath) {
    if (sourcePath.empty()) {
        return {};
    }
    std::error_code ec;
    const auto canon = std::filesystem::weakly_canonical(sourcePath, ec);
    return pathToUtf8(ec ? sourcePath.lexically_normal() : canon);
}

bool probeDirectoryWritable(const std::filesystem::path& directory) {
    const std::filesystem::path probe = directory / "task-pack-write-probe.tmp";
    {
        std::ofstream out(probe, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out << "probe\n";
        if (!out) {
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::remove(probe, ec);
    return !ec || !std::filesystem::exists(probe);
}

bool pathLooksLikeMidBrepProcessDir(const std::filesystem::path& directory) {
    for (const auto& part : directory) {
        if (part == "mid-brep-process") {
            return true;
        }
    }
    return false;
}

} // namespace

TaskPackDirectoryResolveOutcome resolveTaskPackDirectory(const std::filesystem::path& explicitOrEmpty,
                                                         const std::filesystem::path& sourcePath,
                                                         std::string_view checksum,
                                                         std::string_view partId,
                                                         std::string_view openFormat,
                                                         bool forceAutoResolveFailForTest) {
    TaskPackDirectoryResolveOutcome out;
    // 显式非空优先：不得被自动解析覆盖，也不得冒充 auto-resolved。
    if (!explicitOrEmpty.empty()) {
        if (!sourcePath.empty() && sameFilesystemPath(explicitOrEmpty, sourcePath)) {
            out.failMarker = "task-pack-dir-rejects-original-path";
            return out;
        }
        out.ok = true;
        out.usedExplicit = true;
        out.autoResolved = false;
        out.directory = explicitOrEmpty;
        return out;
    }

    if (forceAutoResolveFailForTest) {
        out.failMarker = "task-pack-dir-auto-resolve-failed";
        return out;
    }

    const std::string pathKey = normalizeSourcePathKey(sourcePath);
    std::string idTail;
    if (!checksum.empty()) {
        idTail.assign(checksum);
    } else if (!partId.empty() || !openFormat.empty()) {
        idTail = std::string(partId) + "+" + std::string(openFormat);
    }
    if (pathKey.empty() && idTail.empty()) {
        out.failMarker = "task-pack-dir-auto-resolve-failed";
        return out;
    }

    std::ostringstream material;
    material << pathKey << '|' << idTail;
    const std::string identity = taskPackIdentitySegment(material.str());
    if (identity.empty()) {
        out.failMarker = "task-pack-dir-auto-resolve-failed";
        return out;
    }

    std::filesystem::path resolved;
    try {
        // 固定落在 task-pack/，绝对不得复用 mid-brep-process。
        resolved = std::filesystem::temp_directory_path() / "StepLens" / "task-pack" / identity;
    } catch (const std::filesystem::filesystem_error&) {
        out.failMarker = "task-pack-dir-auto-resolve-failed";
        return out;
    }

    if (pathLooksLikeMidBrepProcessDir(resolved)) {
        out.failMarker = "task-pack-dir-auto-resolve-failed";
        return out;
    }
    if (!sourcePath.empty() && sameFilesystemPath(resolved, sourcePath)) {
        out.failMarker = "task-pack-dir-auto-resolve-failed";
        return out;
    }

    std::error_code ec;
    std::filesystem::create_directories(resolved, ec);
    if (ec || !std::filesystem::is_directory(resolved)) {
        out.failMarker = "task-pack-dir-auto-resolve-failed";
        return out;
    }
    if (!probeDirectoryWritable(resolved)) {
        out.failMarker = "task-pack-dir-auto-resolve-failed";
        return out;
    }

    out.ok = true;
    out.autoResolved = true;
    out.usedExplicit = false;
    out.directory = std::move(resolved);
    return out;
}

} // namespace steplens::slm::workflow
