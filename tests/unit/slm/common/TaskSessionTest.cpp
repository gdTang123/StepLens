#include "slm/common/TaskSession.h"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

std::filesystem::path makeTempDir() {
    const auto root = std::filesystem::temp_directory_path() / "steplens-slm-session";
    std::filesystem::create_directories(root);
    return root;
}

} // namespace

TEST(SlmTaskSession, RejectsOverwriteOfOriginal) {
    const auto dir = makeTempDir();
    const auto original = dir / "customer-part.step";
    {
        std::ofstream out(original, std::ios::binary);
        out << "ORIGINAL-BYTES-V1";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    EXPECT_EQ(session->original().openFormat, "step");
    EXPECT_FALSE(session->original().checksum.empty());

    const std::vector<std::uint8_t> payload{'p', 'r', 'o', 'c'};
    const auto rejected = session->saveProcessResultAs(original, payload);
    EXPECT_EQ(rejected.reason, steplens::slm::SaveRejectReason::TargetIsOriginalPath);
    EXPECT_TRUE(session->originalUnchanged());

    {
        std::ifstream in(original, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(body, "ORIGINAL-BYTES-V1");
    }
}

TEST(SlmTaskSession, SavesToNewPathAndKeepsOriginalChecksum) {
    const auto dir = makeTempDir();
    const auto original = dir / "customer-part.iges";
    const auto artifact = dir / "process" / "support-body.bin";
    {
        std::ofstream out(original, std::ios::binary);
        out << "ORIGINAL-BYTES-V2";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "iges");
    ASSERT_TRUE(session.has_value());
    const auto checksumBefore = session->original().checksum;

    const std::vector<std::uint8_t> payload{'o', 'k'};
    const auto saved = session->saveProcessResultAs(artifact, payload);
    EXPECT_EQ(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(artifact));
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksumBefore);

    {
        std::ifstream in(original, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(body, "ORIGINAL-BYTES-V2");
    }
}

TEST(SlmTaskSession, DetectsOriginalChecksumChangeBeforeSave) {
    const auto dir = makeTempDir();
    const auto original = dir / "customer-part.step";
    const auto artifact = dir / "out.bin";
    {
        std::ofstream out(original, std::ios::binary);
        out << "STABLE";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "TAMPERED";
    }
    EXPECT_FALSE(session->originalUnchanged());
    const auto rejected = session->saveProcessResultAs(artifact, std::vector<std::uint8_t>{1});
    EXPECT_EQ(rejected.reason, steplens::slm::SaveRejectReason::OriginalChecksumChanged);
    EXPECT_FALSE(std::filesystem::exists(artifact));
}
