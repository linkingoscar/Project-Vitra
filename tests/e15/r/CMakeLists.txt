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
r_test(topology)
r_test(receipts)
r_test(resources)
r_test(workspace)

# Reuse the I7 Rust planner directly, without a second ABI or a storage layer.
# Compile this std-only fixture alongside the native tests on the Windows runner.
set(guard "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/vitra_e15_r_guard.exe")
add_custom_command(OUTPUT "${guard}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>"
    COMMAND rustc --edition=2021 --target x86_64-pc-windows-msvc
        "${CMAKE_CURRENT_SOURCE_DIR}/guard.rs" -o "${guard}"
    DEPENDS guard.rs "${PROJECT_SOURCE_DIR}/crates/vitra-core/src/taskbar.rs" VERBATIM)
add_custom_target(vitra_e15_r_guard ALL DEPENDS "${guard}")
add_test(NAME e15.r.guard COMMAND "${guard}")
set_tests_properties(e15.r.guard PROPERTIES LABELS "e15;e15.r" TIMEOUT 15)
