# WP-SLICE：内部切片预览与校核（层厚 0.06 mm）。未验证；非上机层片；非 CLI/SLC。
steplens_add_module(slm_slice
    SliceTypes.cpp
    SliceTypes.h
    SlicePreview.cpp
    SlicePreview.h)
target_link_libraries(steplens_slm_slice PUBLIC steplens::slm_common steplens::slm_geom steplens::slm_layout)
