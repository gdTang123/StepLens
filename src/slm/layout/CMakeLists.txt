# WP-LAYOUT：人工定向/放置、包络与碰撞校核、排版另存。不含自动密排或上机能力。
steplens_add_module(slm_layout
    LayoutTypes.cpp
    LayoutTypes.h
    LayoutCheck.cpp
    LayoutCheck.h
    LayoutPlan.cpp
    LayoutPlan.h)
target_link_libraries(steplens_slm_layout PUBLIC steplens::slm_common steplens::slm_geom)
