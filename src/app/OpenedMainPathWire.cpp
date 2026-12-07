#include "app/OpenedMainPathWire.h"

#include "slm/common/Checksum.h"
#include "slm/common/TaskSession.h"
#include "slm/ui/OpenedDocumentShape.h"
#include "slm/workflow/MainDataFlow.h"
#include "slm/workflow/TaskPackDirResolve.h"

namespace steplens::app {

OpenedMainPathWireOutcome runOpenedMainPathAfterShapeReady(const model::DocumentModel& document,
                                                           std::optional<model::NodeId> nodeId,
                                                           const std::filesystem::path& sourcePath,
                                                           std::string_view openFormat,
                                                           const OpenedMainPathWireOptions& options) {
    OpenedMainPathWireOutcome out;
    // 方案 M：必须有非空工艺形体拷贝；仅 AABB 不得进主路径当中段绿。
    const auto extracted = slm::ui::extractOpenedDocumentShapeMm(document, nodeId, sourcePath, openFormat,
                                                                 slm::ui::kDefaultOpenedLiftZMm);
    if (!extracted.has_value() || extracted->placedShapeMm.IsNull()) {
        out.skippedNoPlacedShape = true;
        out.trace = "opened-mainpath-wire-skipped-no-placed-shape;not-aabb-mid-path-green;"
                    "task-pack-not-saved;not-task-pack-success";
        return out;
    }

    const auto checksum = slm::checksumFile(sourcePath);
    if (!checksum.has_value()) {
        out.trace = "opened-mainpath-wire-checksum-failed;not-memory-only-second-pass-fallback;"
                    "task-pack-not-saved";
        return out;
    }

    slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = extracted->aabb.suggestedPose;
    cfg.placedShapeMm = extracted->placedShapeMm;
    cfg.partId = extracted->aabb.partId;
    cfg.sourcePath = sourcePath;
    cfg.openFormat = std::string(openFormat);
    cfg.checksum = *checksum;
    cfg.rotationLimitNote = extracted->aabb.rotationLimitNote;
    // 默认不注入 midProcessDirectory：走已锁方案 L 自动解析。不锁方案 F，不新做选目录 GUI。

    slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    if (options.forceSecondPassEnvelopeOverflowForTest) {
        flow.setSecondPassEnvelopeOverflowForTest(true);
    }
    out.configured = true;
    out.ran = true;
    out.ok = flow.runMainPath();
    out.mayExport = flow.mayExport();
    out.midBrepReloadedCompensation = flow.midBrepReloadedCompensation();
    out.uniformScaleEnteredDelivery = flow.uniformScaleEnteredDelivery();
    out.midProcessDirectory = flow.midProcessDirectory();
    out.trace = flow.serializeTrace();
    // 诚实旁证：本刀只补产品打开成功路径调用；非上机；非已校准；非产品验收；不闭合第 1/第 3 项。
    out.trace.append(";opened-mainpath-wire-invoked;process-mid-brep-not-machine-ready;"
                     "not-LOCK-ARCH-1-or-3-unconditional-close;not-product-acceptance;"
                     "may-export-not-disk-write");

    // 方案 N：仅当 mayExport==true 才另存任务包；mayExport 单独不等于已落盘。
    if (!out.mayExport) {
        out.trace.append(";task-pack-not-saved-may-export-false");
        return out;
    }

    const auto resolved = slm::workflow::resolveTaskPackDirectory(
        options.taskPackDirectory, sourcePath, *checksum, extracted->aabb.partId, openFormat,
        options.forceTaskPackDirAutoResolveFailForTest);
    if (!resolved.ok) {
        out.trace.append(";");
        out.trace.append(resolved.failMarker.empty() ? "task-pack-dir-auto-resolve-failed"
                                                     : resolved.failMarker);
        out.trace.append(";task-pack-not-saved");
        return out;
    }
    out.taskPackDirectory = resolved.directory;
    if (resolved.autoResolved) {
        out.trace.append(";task-pack-dir-auto-resolved");
    } else if (resolved.usedExplicit) {
        // 显式注入：诚实标记，不得冒充自动解析成功。
        out.trace.append(";task-pack-dir-explicit");
    }

    auto session = slm::TaskSession::openOriginal(sourcePath, openFormat);
    if (!session.has_value()) {
        out.trace.append(";task-pack-session-open-failed;task-pack-not-saved");
        return out;
    }

    // 在局部 MainDataFlow 销毁之前调用已有 saveTaskPackDirectory。
    const slm::SaveOutcome saved = flow.saveTaskPackDirectory(*session, resolved.directory);
    if (saved.reason != slm::SaveRejectReason::Ok) {
        out.trace.append(";task-pack-save-failed;task-pack-not-saved");
        return out;
    }

    out.taskPackSaved = true;
    out.trace.append(";task-pack-saved;not-machine-ready;"
                     "STL-for-BuildStar-geometry-exchange-only;"
                     "not-buildstar-support-role-recognized;"
                     "not-executable-build-package");
    return out;
}

} // namespace steplens::app
