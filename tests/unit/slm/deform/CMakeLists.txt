add_executable(steplens_slm_deform_tests
    DeformPredictionTest.cpp
    ShapeAwareDeformTest.cpp
    SurfaceInverseSolidTest.cpp
    RealMeshTwoPassMinTest.cpp)
target_include_directories(steplens_slm_deform_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(steplens_slm_deform_tests PRIVATE
    steplens::slm_deform
    steplens::occt_kernel
    GTest::gtest_main)
steplens_apply_warnings(steplens_slm_deform_tests)
steplens_apply_exceptions(steplens_slm_deform_tests OFF)
set_target_properties(steplens_slm_deform_tests PROPERTIES FOLDER "tests")

include(GoogleTest)
gtest_discover_tests(steplens_slm_deform_tests
    DISCOVERY_MODE PRE_TEST
    PROPERTIES LABELS "unit;slm")
