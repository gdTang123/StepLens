add_executable(steplens_slm_ui_tests
    ProcessOverlayChannelTest.cpp
    SlmWorkbenchPanelTest.cpp
    OpenedDocumentAabbTest.cpp
    OpenedDocumentShapeTest.cpp
    OpenedSlicePreviewRecordTest.cpp
    TaskPackRoleGeometryTest.cpp
    TaskPackPlateLayoutMapTest.cpp)
target_include_directories(steplens_slm_ui_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(steplens_slm_ui_tests PRIVATE
    steplens::slm_ui
    steplens::slm_layout
    steplens::pipeline
    steplens::model
    GTest::gtest_main
    Qt6::Widgets)
steplens_apply_warnings(steplens_slm_ui_tests)
steplens_apply_exceptions(steplens_slm_ui_tests OFF)
set_target_properties(steplens_slm_ui_tests PROPERTIES FOLDER "tests")

# steplens_add_module / Qt 注入语言开关后去掉重复项，避免 D9025。
get_target_property(_slm_ui_test_opts steplens_slm_ui_tests COMPILE_OPTIONS)
if(_slm_ui_test_opts)
    list(REMOVE_ITEM _slm_ui_test_opts
        "/permissive-" "-permissive-"
        "/Zc:__cplusplus" "-Zc:__cplusplus"
        "/utf-8" "-utf-8")
    set_property(TARGET steplens_slm_ui_tests PROPERTY COMPILE_OPTIONS "${_slm_ui_test_opts}")
endif()

include(GoogleTest)
gtest_discover_tests(steplens_slm_ui_tests
    DISCOVERY_MODE PRE_TEST
    PROPERTIES
        LABELS "unit;slm"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
