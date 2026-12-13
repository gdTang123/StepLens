add_executable(steplens_slm_workflow_tests
    MainDataFlowTest.cpp
    GateSecondPassMainDataFlowTest.cpp
    MidBrepMainDataFlowTest.cpp
    OpenedAabbMainDataFlowTest.cpp
    OpenedShapeSliceMainDataFlowTest.cpp
    OpenedShapeSupportMainDataFlowTest.cpp
    OpenedProductMainPathWireTest.cpp
    ${CMAKE_SOURCE_DIR}/src/app/OpenedMainPathWire.cpp)
target_include_directories(steplens_slm_workflow_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(steplens_slm_workflow_tests PRIVATE
    steplens::slm_workflow
    steplens::slm_ui
    steplens::slm_common
    steplens::model
    GTest::gtest_main)
steplens_apply_warnings(steplens_slm_workflow_tests)
steplens_apply_exceptions(steplens_slm_workflow_tests OFF)
set_target_properties(steplens_slm_workflow_tests PROPERTIES FOLDER "tests")

# Qt 经 slm_ui 注入的语言开关去重，避免 D9025。
get_target_property(_slm_wf_test_opts steplens_slm_workflow_tests COMPILE_OPTIONS)
if(_slm_wf_test_opts)
    list(REMOVE_ITEM _slm_wf_test_opts
        "/permissive-" "-permissive-"
        "/Zc:__cplusplus" "-Zc:__cplusplus"
        "/utf-8" "-utf-8")
    set_property(TARGET steplens_slm_workflow_tests PROPERTY COMPILE_OPTIONS "${_slm_wf_test_opts}")
endif()

include(GoogleTest)
gtest_discover_tests(steplens_slm_workflow_tests
    DISCOVERY_MODE PRE_TEST
    PROPERTIES
        LABELS "unit;slm"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
