#include "mesh/MeshBatch.h"
#include "pipeline/SceneHost.h"
#include "slm/geom/BuildEnvelope.h"
#include "slm/ui/ProcessOverlayChannel.h"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

namespace {

class TrackingSceneHost final : public steplens::SceneHost {
public:
    int resets = 0;
    int clears = 0;
    int enqueues = 0;

    void reset(std::shared_ptr<const steplens::model::DocumentModel> /*model*/) override {
        ++resets;
    }
    void enqueue(steplens::mesh::MeshBatch /*batch*/) override {
        ++enqueues;
    }
    void pump() override {}
    void clear() override {
        ++clears;
    }
    void fitAll() override {}
    [[nodiscard]] int pending() const override {
        return 0;
    }
};

std::filesystem::path makeTempOriginal() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-hook";
    std::filesystem::create_directories(dir);
    const auto path = dir / "customer-original.step";
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "HOOK-ORIGINAL-BYTES";
    return path;
}

} // namespace

TEST(SlmProcessOverlayChannel, EnvelopeReferenceUsesLockedConstants) {
    steplens::slm::ui::ProcessOverlayChannel channel;
    const auto spec = channel.envelopeReference();
    EXPECT_DOUBLE_EQ(spec.widthXMm, steplens::slm::BuildEnvelopeMm::kWidthX);
    EXPECT_DOUBLE_EQ(spec.depthYMm, steplens::slm::BuildEnvelopeMm::kDepthY);
    EXPECT_DOUBLE_EQ(spec.publicHeightZMm, steplens::slm::BuildEnvelopeMm::kHeightZ);
    EXPECT_TRUE(spec.rejectsTopFullZ);
    EXPECT_TRUE(spec.rejectsOneMeter);
    EXPECT_DOUBLE_EQ(steplens::slm::BuildEnvelopeMm::kWidthX, 425.0);
    EXPECT_DOUBLE_EQ(steplens::slm::BuildEnvelopeMm::kHeightZ, 420.0);
}

TEST(SlmProcessOverlayChannel, AttachUsesRedrawWithoutMutatingSceneHostOrOriginal) {
    TrackingSceneHost host;
    int redraws = 0;
    steplens::slm::ui::ProcessOverlayChannel channel;
    const auto original = makeTempOriginal();
    channel.bindOriginalPath(original);
    channel.attach(&host, [&redraws] { ++redraws; });
    EXPECT_TRUE(channel.attached());
    EXPECT_TRUE(channel.hostMutatingCallsForbidden());

    channel.setEnvelopeReferenceVisible(true);
    EXPECT_TRUE(channel.envelopeReferenceVisible());
    EXPECT_GE(redraws, 1);
    EXPECT_EQ(host.resets, 0);
    EXPECT_EQ(host.clears, 0);
    EXPECT_EQ(host.enqueues, 0);

    channel.clearProcessDisplayLayers();
    EXPECT_FALSE(channel.envelopeReferenceVisible());
    EXPECT_EQ(host.resets, 0);
    EXPECT_EQ(host.clears, 0);

    {
        std::ifstream in(original, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(body, "HOOK-ORIGINAL-BYTES");
    }
    EXPECT_EQ(channel.boundOriginalPath(), original);
    channel.detach();
    EXPECT_FALSE(channel.attached());
    EXPECT_EQ(host.resets, 0);
    EXPECT_EQ(host.clears, 0);
}
