set(r_dir "${PROJECT_SOURCE_DIR}/native/e15/r")
add_library(vitra_e15_r_editor STATIC "${r_dir}/editor.cpp" "${r_dir}/window.cpp")
target_link_libraries(vitra_e15_r_editor PUBLIC vitra_host)

function(r_test scenario)
    vitra_e15_test(r "${scenario}" "${scenario}.cpp")
    target_link_libraries(vitra_e15_r_${scenario} PRIVATE vitra_e15_r_editor vitra_host vitra_synthetic)
    set_tests_properties("e15.r.${scenario}" PROPERTIES RUN_SERIAL TRUE)
endfunction()

r_test(layout)
r_test(window)
