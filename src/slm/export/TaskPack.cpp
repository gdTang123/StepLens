#include "slm/export/TaskPack.h"

#include "slm/common/ProcessWindow.h"
#include "slm/export/AsciiStlWriter.h"
#include "slm/layout/LayoutCheck.h"
#include "slm/support/SupportCheck.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>

#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>

namespace steplens::slm::export_ {
namespace {

TaskPackCheckResult failEnvelope(EnvelopeVerdict verdict, const char* message) {
    TaskPackCheckResult result;
    result.status = TaskPackCheckStatus::EnvelopeFailed;
    result.envelopeVerdict = verdict;
    result.message = message;
    return result;
}

bool roleEnvelopeOk(const layout::WorldAabbMm& aabb, EnvelopeVerdict* outVerdict, const char** outMsg) {
    const EnvelopeVerdict extents = checkConservativeAabbExtentsMm(aabb.sizeX(), aabb.sizeY(), aabb.sizeZ());
    if (extents != EnvelopeVerdict::Accept) {
        *outVerdict = extents;
        *outMsg = "角色包围盒尺寸未通过保守包络规则（含 Z 不顶满 / 拒绝 1 m）";
        return false;
    }
    if (aabb.min.x < 0.0 || aabb.min.y < 0.0 || aabb.min.z < 0.0 || aabb.max.x > BuildEnvelopeMm::kWidthX ||
        aabb.max.y > BuildEnvelopeMm::kDepthY) {
        *outVerdict = EnvelopeVerdict::RejectExceedsXY;
        *outMsg = "角色超出成形缸 XY 范围";
        return false;
    }
    if (aabb.max.z > BuildEnvelopeMm::kHeightZ) {
        *outVerdict = EnvelopeVerdict::RejectExceedsZ;
        *outMsg = "角色 Z 超过成形缸 420 mm";
        return false;
    }
    if (aabb.max.z == BuildEnvelopeMm::kHeightZ || aabb.sizeZ() == BuildEnvelopeMm::kHeightZ) {
        *outVerdict = EnvelopeVerdict::RejectZTopFull;
        *outMsg = "角色顶满成形缸 Z=420 mm";
        return false;
    }
    *outVerdict = EnvelopeVerdict::Accept;
    *outMsg = "";
    return true;
}

bool sameFilePath(const std::filesystem::path& a, const std::filesystem::path& b) {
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

bool writeBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    if (!bytes.empty()) {
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    return static_cast<bool>(out);
}

} // namespace

void TaskPack::clear() {
    m_part = RoleMeshBox{};
    m_part.role = TaskPackRole::PartCompensated;
    m_support = RoleMeshBox{};
    m_support.role = TaskPackRole::Support;
    m_compensation = RoleMeshBox{};
    m_compensation.role = TaskPackRole::Compensation;
    m_hasInterferenceContext = false;
    m_interferenceSolidMm.Nullify();
    m_interferenceSupports.clear();
}

RoleMeshBox& TaskPack::mutableRole(TaskPackRole role) {
    switch (role) {
    case TaskPackRole::PartCompensated:
        return m_part;
    case TaskPackRole::Support:
        return m_support;
    case TaskPackRole::Compensation:
        return m_compensation;
    }
    return m_part;
}

const RoleMeshBox* TaskPack::role(TaskPackRole role) const noexcept {
    switch (role) {
    case TaskPackRole::PartCompensated:
        return m_part.present ? &m_part : nullptr;
    case TaskPackRole::Support:
        return m_support.present ? &m_support : nullptr;
    case TaskPackRole::Compensation:
        return m_compensation.present ? &m_compensation : nullptr;
    }
    return nullptr;
}

void TaskPack::setRoleBox(TaskPackRole role, layout::WorldAabbMm worldBox) {
    RoleMeshBox& slot = mutableRole(role);
    slot.role = role;
    slot.box = std::move(worldBox);
    slot.stlBytes.clear();
    slot.present = true;
}

void TaskPack::setRoleMeshStl(TaskPackRole role, layout::WorldAabbMm envelopeAabb,
                              std::vector<std::uint8_t> asciiStlBytes) {
    RoleMeshBox& slot = mutableRole(role);
    slot.role = role;
    slot.box = std::move(envelopeAabb);
    slot.stlBytes = std::move(asciiStlBytes);
    slot.present = true;
}

void TaskPack::setSupportSolidInterferenceContext(const TopoDS_Shape& solidMm,
                                                  std::vector<support::SupportDefinition> supports) {
    m_interferenceSolidMm = solidMm;
    m_interferenceSupports = std::move(supports);
    m_hasInterferenceContext = !m_interferenceSolidMm.IsNull();
}

bool TaskPack::allRolesPresent() const noexcept {
    return m_part.present && m_support.present && m_compensation.present;
}

TaskPackCheckResult TaskPack::check() const {
    TaskPackCheckResult result;
    if (!m_part.present && !m_support.present && !m_compensation.present) {
        result.status = TaskPackCheckStatus::EmptyPack;
        result.message = "任务包为空";
        return result;
    }
    if (!allRolesPresent()) {
        result.status = TaskPackCheckStatus::MissingRole;
        result.message = "角色不齐全：需要 part-compensated、support、compensation 分文件";
        return result;
    }

    const RoleMeshBox* roles[3] = {&m_part, &m_support, &m_compensation};
    for (const RoleMeshBox* r : roles) {
        EnvelopeVerdict verdict = EnvelopeVerdict::Accept;
        const char* msg = "";
        if (!roleEnvelopeOk(r->box, &verdict, &msg)) {
            return failEnvelope(verdict, msg);
        }
    }

    // 明显干涉：零件/补偿 与支撑。面接触（max==min）不构成 aabbsCollide，合法附着可通过。
    // part-compensated 与 compensation 同源重合不互判。
    // 合成盒角色：AABB 体积交叉即失败（含自底板升起、顶面不超过实体顶的穿入）。
    // 自定义网格角色：不得用并集 AABB「自底板升起且不超出顶面」放行；须逐根支撑对照实体本身。
    // 悬垂空腔合法柱不得仅因与世界 AABB 体积交叉被误杀。
    const bool customMeshRoles = m_part.hasCustomStl() && m_support.hasCustomStl();
    if (!customMeshRoles) {
        if (layout::aabbsCollide(m_part.box, m_support.box) ||
            layout::aabbsCollide(m_compensation.box, m_support.box)) {
            result.status = TaskPackCheckStatus::InterferenceFailed;
            result.message = "角色之间存在明显干涉，不得导出";
            return result;
        }
    } else if (!m_hasInterferenceContext) {
        // 无逐根实体上下文：不得退回并集 AABB 放宽枝；体积交叉即失败。
        if (layout::aabbsCollide(m_part.box, m_support.box) ||
            layout::aabbsCollide(m_compensation.box, m_support.box)) {
            result.status = TaskPackCheckStatus::InterferenceFailed;
            result.message = "自定义网格角色缺少逐根实体干涉上下文且包围盒交叉，不得导出";
            return result;
        }
    } else {
        Bnd_Box solidBox;
        BRepBndLib::Add(m_interferenceSolidMm, solidBox);
        solidBox.SetGap(0.0);
        if (solidBox.IsVoid()) {
            result.status = TaskPackCheckStatus::InterferenceFailed;
            result.message = "干涉实体包围盒无效，不得导出";
            return result;
        }
        const double solidZmin = solidBox.CornerMin().Z();
        const double solidZmax = solidBox.CornerMax().Z();
        const layout::WorldAabbMm solidWorld{{solidBox.CornerMin().X(), solidBox.CornerMin().Y(), solidZmin},
                                             {solidBox.CornerMax().X(), solidBox.CornerMax().Y(), solidZmax}};
        for (const support::SupportDefinition& s : m_interferenceSupports) {
            if (s.suppressed) {
                continue;
            }
            const layout::WorldAabbMm w = support::worldAabbOf(s);
            if (w.max.z > solidZmax + 1.0e-9) {
                result.status = TaskPackCheckStatus::InterferenceFailed;
                result.message = "逐根支撑超出实体顶面，不得导出;per-support-solid-interference";
                return result;
            }
            if (!layout::aabbsCollide(solidWorld, w)) {
                continue;
            }
            // 并集 min.z==0 不得放过其中浮空单根。
            if (w.min.z > 1.0e-6) {
                result.status = TaskPackCheckStatus::InterferenceFailed;
                result.message = "逐根支撑浮空且与实体包围盒交叉，不得导出;per-support-solid-interference";
                return result;
            }
            if (support::supportPenetratesSolidAboveAttachmentBand(s, m_interferenceSolidMm, solidZmin)) {
                result.status = TaskPackCheckStatus::InterferenceFailed;
                result.message = "逐根支撑柱身进入实体内部，不得导出;per-support-solid-interference;"
                                 "classifier-in-above-attachment-band";
                return result;
            }
        }
    }

    result.status = TaskPackCheckStatus::Pass;
    result.message = "任务包校核通过（未验证；STL 仅面向 BuildStar 的工艺几何交换；非上机、非建造包）";
    return result;
}

std::vector<std::uint8_t> TaskPack::serializeManifest(const TaskSession& session) const {
    std::ostringstream out;
    out << "steplens-slm-taskpack-v1\n";
    out << "status=unverified;not-machine-ready;not-build-package;not-FAR;not-CLI;not-SLC;"
           "not-MakeStar-executable\n";
    out << "note=STL-for-BuildStar-geometry-exchange-only;not-confirmed-machine-ready;"
           "process-intent-not-confirmed-parameter-pack\n";
    out << "device_locked_name=华曙 FS421\n";
    out << "device_official_name=FS421M\n";
    out << "material_intent=TC4\n";
    out << "material_official_intent_name=FS Ti6Al4V\n";
    out << "layer_thickness_mm=" << ProcessWindowRecord::layerThicknessMm() << "\n";
    out << "slice_check_layer_thickness_mm=" << ProcessWindowRecord::layerThicknessMm() << "\n";
    out << "scan_strategy=待写入\n";
    out << "heat_treatment=待写入\n";
    out << "units=mm\n";
    out << "coordinate_system=成形板/成形缸原点；Z 为建造方向；右手系（默认；见分角色字段）\n";
    out << "part-compensated.coordinate_system=成形板/成形缸原点；Z 为建造方向；右手系\n";
    out << "support.coordinate_system=成形板/成形缸原点；Z 为建造方向；右手系\n";
    out << "compensation.coordinate_system=变形局部/零件坐标系（根部 x=0，基板 "
           "z=0）；写出与此一致，不是成形板系\n";
    out << "envelope=成形缸-FS421M-425x425x420mm；Z 不顶满\n";
    out << "envelope_collision_frame=成形板系；compensation 以变到成形板系后的 AABB 参与校核；"
           "同源 part-compensated/compensation 不互判干涉\n";
    const TaskPackCheckResult checked = check();
    out << "envelope_collision_verdict=" << (checked.mayExport() ? "pass" : "fail") << "\n";
    out << "envelope_collision_message=" << checked.message << "\n";
    out << "original_path=" << session.original().path.string() << "\n";
    out << "original_checksum=" << session.original().checksum << "\n";
    out << "original_open_format=" << session.original().openFormat << "\n";
    out << "version=steplens-slm-taskpack-0.1\n";
    out << "roles=part-compensated.stl;support.stl;compensation.stl\n";
    out << "role_files_separate=always;even-if-same-pose\n";
    out << "stl_format=ASCII\n";
    if (m_part.present) {
        out << "part-compensated aabb=(" << m_part.box.min.x << "," << m_part.box.min.y << ","
            << m_part.box.min.z << ")-(" << m_part.box.max.x << "," << m_part.box.max.y << ","
            << m_part.box.max.z << ")\n";
    }
    if (m_support.present) {
        out << "support aabb=(" << m_support.box.min.x << "," << m_support.box.min.y << ","
            << m_support.box.min.z << ")-(" << m_support.box.max.x << "," << m_support.box.max.y << ","
            << m_support.box.max.z << ")\n";
    }
    if (m_compensation.present) {
        out << "compensation aabb=(" << m_compensation.box.min.x << "," << m_compensation.box.min.y << ","
            << m_compensation.box.min.z << ")-(" << m_compensation.box.max.x << ","
            << m_compensation.box.max.y << "," << m_compensation.box.max.z << ")\n";
    }
    const std::string text = out.str();
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

SaveOutcome TaskPack::saveCheckedPackDirectory(const TaskSession& session,
                                               const std::filesystem::path& directory) const {
    SaveOutcome outcome;
    if (sameFilePath(directory, session.original().path)) {
        outcome.reason = SaveRejectReason::TargetIsOriginalPath;
        return outcome;
    }
    if (!std::filesystem::is_regular_file(session.original().path)) {
        outcome.reason = SaveRejectReason::OriginalMissing;
        return outcome;
    }
    if (!session.originalUnchanged()) {
        outcome.reason = SaveRejectReason::OriginalChecksumChanged;
        return outcome;
    }

    const TaskPackCheckResult checked = check();
    if (!checked.mayExport()) {
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }

    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) {
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }

    const auto partBytes =
        m_part.hasCustomStl() ? m_part.stlBytes : writeAsciiBoxStl("part-compensated", m_part.box);
    const auto supportBytes =
        m_support.hasCustomStl() ? m_support.stlBytes : writeAsciiBoxStl("support", m_support.box);
    const auto compensationBytes = m_compensation.hasCustomStl()
                                       ? m_compensation.stlBytes
                                       : writeAsciiBoxStl("compensation", m_compensation.box);
    const auto manifestBytes = serializeManifest(session);

    // 写出前再次确认原件未变。
    if (!session.originalUnchanged()) {
        outcome.reason = SaveRejectReason::OriginalChecksumChanged;
        return outcome;
    }

    const auto partPath = directory / "part-compensated.stl";
    const auto supportPath = directory / "support.stl";
    const auto compensationPath = directory / "compensation.stl";
    const auto manifestPath = directory / "task-manifest.txt";

    if (!writeBytes(partPath, partBytes) || !writeBytes(supportPath, supportBytes) ||
        !writeBytes(compensationPath, compensationBytes) || !writeBytes(manifestPath, manifestBytes)) {
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }

    // 说明亦可经会话单文件写出路径校验；此处目录写出后用会话再写一份确认路径保护语义。
    const SaveOutcome manifestViaSession = session.saveProcessResultAs(manifestPath, manifestBytes);
    if (manifestViaSession.reason != SaveRejectReason::Ok) {
        outcome.reason = manifestViaSession.reason;
        return outcome;
    }

    outcome.reason = SaveRejectReason::Ok;
    outcome.writtenPath = directory;
    return outcome;
}

} // namespace steplens::slm::export_
