#pragma once

// 可选、单独部署的开源 FEM 适配层占位。
// 本包未集成 CalculiX / MOOSE / FEniCS 或其他求解器，不承诺采购商业求解器。
// 任务 A 默认使用自研分层线弹性简化求解（LayeredInherentStrainSolver）。
namespace steplens::slm::deform::backend {

inline constexpr const char* kStatus = "not-integrated-optional-adapter-only";

} // namespace steplens::slm::deform::backend
