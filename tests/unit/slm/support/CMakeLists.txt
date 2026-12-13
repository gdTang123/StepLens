add_executable(steplens_slm_support_tests SupportPlanTest.cpp)
target_include_directories(steplens_slm_support_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(steplens_slm_support_tests PRIVATE
    steplens::slm_support
    steplens::occt_kernel
    GTest::gtest_main)
steplens_apply_warnings(steplens_slm_support_tests)
steplens_apply_exceptions(steplens_slm_support_tests OFF)
set_target_properties(steplens_slm_support_tests PROPERTIES FOLDER "tests")

include(GoogleTest)
gtest_discover_tests(steplens_slm_support_tests
    DISCOVERY_MODE PRE_TEST
    PROPERTIES LABELS "unit;slm")
