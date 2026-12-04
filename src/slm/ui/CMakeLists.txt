# WP-HOOK：停靠面板框架、成形缸参考显示、工艺层叠加通道；只读 AABB / 形体拷贝适配器。
steplens_add_module(slm_ui
    ProcessOverlayChannel.cpp
    ProcessOverlayChannel.h
    OpenedDocumentAabb.cpp
    OpenedDocumentAabb.h
    OpenedDocumentShape.cpp
    OpenedDocumentShape.h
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
