# WP-SUP：可编辑规则支撑生成/抑制/局部调整、包络与干涉校核、另存。
# 不含全自动重生成、GUI 或上机/BuildStar 角色承诺。
steplens_add_module(slm_support
    SupportTypes.cpp
    SupportTypes.h
    SupportCheck.cpp
    SupportCheck.h
    SupportPlan.cpp
    SupportPlan.h)
target_link_libraries(steplens_slm_support PUBLIC steplens::slm_common steplens::slm_geom steplens::slm_layout)
