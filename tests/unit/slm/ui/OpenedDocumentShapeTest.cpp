#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/ui/OpenedDocumentShape.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <IFSelect_ReturnStatus.hxx>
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

} // namespace

TEST(SlmOpenedDocumentShape, StepBoxCopyPlacedMmMatchesSuggestedPose) {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-opened-shape";
    std::filesystem::create_directories(dir);
    const auto path = dir / "shape-box.step";
    ASSERT_TRUE(writeBoxStep(path));
    auto model = loadDocument(path);
    ASSERT_TRUE(model);

    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, path, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    EXPECT_FALSE(extracted->placedShapeMm.IsNull());
    EXPECT_NEAR(extracted->aabb.localBoxMm.sizeX(), 10.0, 1e-6);
    EXPECT_NEAR(extracted->aabb.localBoxMm.sizeY(), 20.0, 1e-6);
    EXPECT_NEAR(extracted->aabb.localBoxMm.sizeZ(), 30.0, 1e-6);
    EXPECT_GT(extracted->aabb.suggestedPose.translation.z, 0.0);
    EXPECT_NE(extracted->aabb.rotationLimitNote.find("world-shape-copy"), std::string::npos);

    steplens::slm::layout::RigidPoseMm custom = extracted->aabb.suggestedPose;
    custom.yawRadians = 0.25;
    const auto placed = steplens::slm::ui::copyOpenedShapePlacedMm(*model, std::nullopt, custom);
    ASSERT_TRUE(placed.has_value());
    EXPECT_FALSE(placed->IsNull());

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}
