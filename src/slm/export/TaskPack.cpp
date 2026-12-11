#include "slm/export/TaskPack.h"

#include "slm/common/ProcessWindow.h"
#include "slm/export/AsciiStlWriter.h"
#include "slm/layout/LayoutCheck.h"

#include <fstream>
#include <sstream>
#include <system_error>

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

    // 明显干涉：零件/补偿 与支撑。面接触（max==min）可通过。
    // part-compensated 与 compensation 同源重合不互判。
    // 网格驱动悬垂：支撑柱自底板伸入零件世界 AABB 空腔时，保守 AABB 体积交叉会误杀；
    // 仍拒绝撑出零件顶面或非自底板的浮空交叉。包络闸与 SupportCheck 穿入闸不关。
    const auto supportRoleObviousInterference = [](const layout::WorldAabbMm& solid,
                                                   const layout::WorldAabbMm& support) -> bool {
        const bool overlapXy = support.min.x < solid.max.x && support.max.x > solid.min.x &&
                               support.min.y < solid.max.y && support.max.y > solid.min.y;
        if (!overlapXy) {
            return false;
        }
        // 面接触或完全在底面以下：无体积交叉。
        if (!(support.max.z > solid.min.z)) {
            return false;
        }
        // 撑出零件顶面：明显干涉。
        if (support.max.z > solid.max.z + 1.0e-9) {
            return true;
        }
        // 浮空支撑与实体体积交叉：明显干涉。
        if (support.min.z > 1.0e-6) {
            return true;
        }
        // 自底板伸入实体 Z 跨度：悬垂下表面支撑的 AABB 假阳性，不在此单独定罪。
        return false;
    };
    if (supportRoleObviousInterference(m_part.box, m_support.box) ||
        supportRoleObviousInterference(m_compensation.box, m_support.box)) {
        result.status = TaskPackCheckStatus::InterferenceFailed;
        result.message = "角色之间存在明显干涉，不得导出";
        return result;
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
