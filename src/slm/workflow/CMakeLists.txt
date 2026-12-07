# WP-INT：主数据流贯通编排。只调已公布契约；未验证；非上机；非建造包。
steplens_add_module(slm_workflow
    MainDataFlow.cpp
    MainDataFlow.h
    TaskPackDirResolve.cpp
    TaskPackDirResolve.h)
target_link_libraries(steplens_slm_workflow PUBLIC
    steplens::slm_common
    steplens::slm_geom
    steplens::slm_layout
    steplens::slm_support
    steplens::slm_deform
    steplens::slm_slice
    steplens::slm_export)
