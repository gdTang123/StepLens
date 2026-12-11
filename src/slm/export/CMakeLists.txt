# WP-PACK：面向 BuildStar 的工艺几何任务包骨架（分文件 STL + 说明）。
# 未验证；非上机；非建造包；不写 .FAR/CLI/SLC。
steplens_add_module(slm_export
    TaskPackTypes.h
    AsciiStlWriter.cpp
    AsciiStlWriter.h
    TaskPack.cpp
    TaskPack.h)
target_link_libraries(steplens_slm_export PUBLIC
    steplens::slm_common
    steplens::slm_geom
    steplens::slm_layout
    steplens::slm_support)
