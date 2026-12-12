#include "slm/ui/ProcessOverlayChannel.h"
#include "slm/ui/SlmWorkbenchPanel.h"
#include "slm/ui/TaskPackPlateLayoutPanel.h"
#include "slm/ui/TaskPackRolePreviewPanel.h"

#include <QApplication>
#include <QCheckBox>
#include <QLabel>

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

namespace {

int argc = 1;
char arg0[] = "steplens_slm_ui_tests";
char* argv[] = {arg0, nullptr};

QApplication& ensureApp() {
    if (QApplication::instance() == nullptr) {
        static QApplication app(argc, argv);
        return app;
    }
    return *static_cast<QApplication*>(QApplication::instance());
}

} // namespace

TEST(SlmWorkbenchPanel, ConstructsFrameworkUiWithoutWritingOriginal) {
    ensureApp();
    steplens::slm::ui::ProcessOverlayChannel channel;
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-hook-panel";
    std::filesystem::create_directories(dir);
    const auto original = dir / "panel-original.step";
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "PANEL-ORIGINAL";
    }
    channel.bindOriginalPath(original);

    steplens::slm::ui::SlmWorkbenchPanel panel(&channel);
    EXPECT_NE(panel.findChild<QLabel*>(QStringLiteral("slmWorkbenchBanner")), nullptr);
    auto* toggle = panel.findChild<QCheckBox*>(QStringLiteral("slmEnvelopeReferenceToggle"));
    ASSERT_NE(toggle, nullptr);
    toggle->setChecked(true);
    EXPECT_TRUE(channel.envelopeReferenceVisible());

    auto* envelopeLabel = panel.findChild<QLabel*>(QStringLiteral("slmEnvelopeReferenceLabel"));
    ASSERT_NE(envelopeLabel, nullptr);
    EXPECT_TRUE(envelopeLabel->text().contains(QStringLiteral("425")));
    EXPECT_TRUE(envelopeLabel->text().contains(QStringLiteral("420")));
    EXPECT_TRUE(steplens::slm::ui::SlmWorkbenchPanel::frameworkTitle().contains(QStringLiteral("切片")));
    EXPECT_NE(panel.taskPackRolePreviewPanel(), nullptr);
    EXPECT_NE(panel.findChild<QLabel*>(QStringLiteral("taskPackRolePreviewBanner")), nullptr);
    EXPECT_NE(panel.taskPackPlateLayoutPanel(), nullptr);
    EXPECT_NE(panel.findChild<QLabel*>(QStringLiteral("taskPackPlateLayoutBanner")), nullptr);
    EXPECT_TRUE(panel.findChild<QLabel*>(QStringLiteral("taskPackPlateLayoutBanner"))
                    ->text()
                    .contains(QStringLiteral("排版位置")));

    panel.shutdownSessionUi();
    EXPECT_FALSE(channel.envelopeReferenceVisible());
    EXPECT_FALSE(channel.attached());

    {
        std::ifstream in(original, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(body, "PANEL-ORIGINAL");
    }
}
