#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/ui/OpenedDocumentAabb.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESControl_Writer.hxx>
#include <STEPControl_Writer.hxx>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <string>

namespace {

std::string pathUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

bool writeBoxStep(const std::filesystem::path& path) {
    STEPControl_Writer writer;
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape();
    if (writer.Transfer(box, STEPControl_AsIs) != IFSelect_RetDone) {
        return false;
    }
    return writer.Write(pathUtf8(path).c_str()) == IFSelect_RetDone;
}

bool writeBoxIges(const std::filesystem::path& path) {
    IGESControl_Writer writer;
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape();
    if (!writer.AddShape(box)) {
        return false;
    }
    return static_cast<bool>(writer.Write(pathUtf8(path).c_str(), false));
}

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-opened-aabb";
    std::filesystem::create_directories(dir);
    return dir;
}

std::shared_ptr<const steplens::model::DocumentModel> loadDocument(const std::filesystem::path& path) {
    steplens::ProgressSink sink;
    sink.reset(static_cast<std::uint64_t>(std::filesystem::file_size(path)));
    auto loader = steplens::io::makeLoader(path);
    if (!loader) {
        return nullptr;
    }
    auto loaded = loader->load(path, {}, sink, steplens::CancelToken{});
    if (!loaded.ok()) {
        return nullptr;
    }
    auto built =
        steplens::model::DocumentModel::build(std::move(loaded.value()), sink, steplens::CancelToken{});
    if (!built.ok()) {
        return nullptr;
    }
    return built.value();
}

void expectBoxSizes(const steplens::slm::layout::LocalAabbMm& box) {
    EXPECT_NEAR(box.sizeX(), 10.0, 1e-6);
    EXPECT_NEAR(box.sizeY(), 20.0, 1e-6);
    EXPECT_NEAR(box.sizeZ(), 30.0, 1e-6);
}

} // namespace

TEST(SlmOpenedDocumentAabb, StepBoxYields10x20x30MmWithLift) {
    const auto dir = tempDir();
    const auto path = dir / "box-opened.step";
    ASSERT_TRUE(writeBoxStep(path));
    auto model = loadDocument(path);
    ASSERT_TRUE(model);

    const auto summary = steplens::slm::ui::extractOpenedDocumentAabbMm(
        *model, std::nullopt, path, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(summary.has_value());
    expectBoxSizes(summary->localBoxMm);
    EXPECT_EQ(summary->partId, "opened-step");
    EXPECT_EQ(summary->openFormat, "step");
    const auto world =
        steplens::slm::layout::worldAabbFromLocalYaw(summary->localBoxMm, summary->suggestedPose);
    EXPECT_GT(world.min.z, 0.0);
    EXPECT_NEAR(world.min.z, steplens::slm::ui::kDefaultOpenedLiftZMm, 1e-9);
    EXPECT_NE(summary->rotationLimitNote.find("world-aabb-only"), std::string::npos);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedDocumentAabb, IgesBoxYieldsSameAdapterSizes) {
    const auto dir = tempDir();
    const auto path = dir / "box-opened.iges";
    ASSERT_TRUE(writeBoxIges(path));
    auto model = loadDocument(path);
    ASSERT_TRUE(model);

    const auto summary = steplens::slm::ui::extractOpenedDocumentAabbMm(
        *model, std::nullopt, path, "iges", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(summary.has_value());
    expectBoxSizes(summary->localBoxMm);
    EXPECT_EQ(summary->partId, "opened-iges");
    EXPECT_EQ(summary->openFormat, "iges");
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedDocumentAabb, ZeroLiftKeepsWorldZminNonPositive) {
    const auto dir = tempDir();
    const auto path = dir / "box-nolift.step";
    ASSERT_TRUE(writeBoxStep(path));
    auto model = loadDocument(path);
    ASSERT_TRUE(model);

    const auto summary =
        steplens::slm::ui::extractOpenedDocumentAabbMm(*model, std::nullopt, path, "step", 0.0);
    ASSERT_TRUE(summary.has_value());
    const auto world =
        steplens::slm::layout::worldAabbFromLocalYaw(summary->localBoxMm, summary->suggestedPose);
    EXPECT_LE(world.min.z, 0.0);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}
