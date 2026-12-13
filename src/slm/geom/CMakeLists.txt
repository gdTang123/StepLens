steplens_add_module(slm_geom
    BuildEnvelope.cpp
    BuildEnvelope.h)
target_link_libraries(steplens_slm_geom PUBLIC steplens::slm_common)
