# WP-DEF-A：任务 A 软件与方法门（等效残应变 + 按层静力 + 单独释放步）。
# opened 可对已摆放形体做截面感知；可链 kernel（含 TKBO）；禁止 occt_vis / TKOpenGl。
# 成果未验证；不是已校准精度；均匀三轴缩放仅对照；未集成外部 FEM。
steplens_add_module(slm_deform
    DeformTypes.cpp
    DeformTypes.h
    LayeredInherentStrainSolver.cpp
    LayeredInherentStrainSolver.h
    DeformPrediction.cpp
    DeformPrediction.h
    backend/OptionalFemBackend.h)
target_link_libraries(steplens_slm_deform PUBLIC steplens::slm_common steplens::occt_kernel)
