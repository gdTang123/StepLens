qt_add_executable(StepLens
    main.cpp
    settings/Settings.h
    settings/Settings.cpp
    MainWindow.h
    MainWindow.cpp
    OpenedMainPathWire.h
    OpenedMainPathWire.cpp
    FileAssociation.h
    FileAssociation.cpp
    StatusNotice.h
    StatusNotice.cpp)

# 方案 M：产品 opened 薄接线调用 MainDataFlow；禁给 workflow 加链 occt_vis / TKOpenGl。
target_link_libraries(StepLens PRIVATE
    steplens::core
    steplens::pipeline
    steplens::ui
    steplens::viewer
    steplens::slm_ui
    steplens::slm_workflow
    steplens::slm_common
    Qt6::Widgets)
target_include_directories(StepLens PRIVATE "${CMAKE_SOURCE_DIR}/src")
# 先链 Qt，再套警告。Qt 已经注入 utf-8 / permissive / Zc:__cplusplus，这里只补 /EHsc。
steplens_apply_warnings(StepLens)
steplens_apply_exceptions(StepLens OFF)

set_target_properties(StepLens PROPERTIES
    WIN32_EXECUTABLE TRUE
    OUTPUT_NAME "StepLens"
    FOLDER "app")
