# WP-HOOK：停靠面板、成形缸参考、工艺层叠加通道、opened 内部切片预览、
# 任务包三角色只读投影、成形缸排版位置只读俯视。
# 只读 AABB / 形体拷贝适配器。禁止链 occt_vis / TKOpenGl。
steplens_add_module(slm_ui
    ProcessOverlayChannel.cpp
    ProcessOverlayChannel.h
    OpenedDocumentAabb.cpp
    OpenedDocumentAabb.h
    OpenedDocumentShape.cpp
    OpenedDocumentShape.h
    OpenedSlicePreviewRecord.cpp
    OpenedSlicePreviewRecord.h
    SlicePreviewSectionCanvas.cpp
    SlicePreviewSectionCanvas.h
    SlicePreviewSectionPanel.cpp
    SlicePreviewSectionPanel.h
    TaskPackRoleGeometry.cpp
    TaskPackRoleGeometry.h
    TaskPackRoleMeshCanvas.cpp
    TaskPackRoleMeshCanvas.h
    TaskPackRolePreviewPanel.cpp
    TaskPackRolePreviewPanel.h
    TaskPackPlateLayoutMap.cpp
    TaskPackPlateLayoutMap.h
    TaskPackPlateLayoutCanvas.cpp
    TaskPackPlateLayoutCanvas.h
    TaskPackPlateLayoutPanel.cpp
    TaskPackPlateLayoutPanel.h
    SlmWorkbenchPanel.cpp
    SlmWorkbenchPanel.h)
target_link_libraries(steplens_slm_ui PUBLIC
    steplens::slm_geom
    steplens::slm_layout
    steplens::pipeline
    steplens::model
    Qt6::Widgets)

# steplens_add_module 在链接 Qt 之前套了语言开关。Qt 会再注入同一组，MSVC 会报 D9025。
get_target_property(_slm_ui_opts steplens_slm_ui COMPILE_OPTIONS)
if(_slm_ui_opts)
    list(REMOVE_ITEM _slm_ui_opts
        "/permissive-" "-permissive-"
        "/Zc:__cplusplus" "-Zc:__cplusplus"
        "/utf-8" "-utf-8")
    set_property(TARGET steplens_slm_ui PROPERTY COMPILE_OPTIONS "${_slm_ui_opts}")
endif()
