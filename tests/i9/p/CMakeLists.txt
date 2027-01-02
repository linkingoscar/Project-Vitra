# All observations stay outside the product libraries and portable ZIPs.
set(obs_dir "${CMAKE_BINARY_DIR}/i91-observe")
file(MAKE_DIRECTORY "${obs_dir}")
add_executable(vitra_i9_p_tree tree.cpp)
target_link_libraries(vitra_i9_p_tree PRIVATE vitra_scene crypt32 advapi32 psapi)
target_include_directories(vitra_i9_p_tree PRIVATE "${PROJECT_SOURCE_DIR}/native")
add_test(NAME i9.p.tree COMMAND vitra_i9_p_tree
    "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe" --smoke)
set_tests_properties(i9.p.tree PROPERTIES LABELS "i9;i9.p" TIMEOUT 125 RUN_SERIAL TRUE
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}" FIXTURES_SETUP i91_load)

# Add scopes only in a test translation unit made from the verified snapshot.
# Keep the pinned source, generated shaders and production renderer unchanged.
set(renderer "${PROJECT_SOURCE_DIR}/third-party/atrium/native/core/render")
set(marked "${CMAKE_CURRENT_BINARY_DIR}/marked_renderer.cpp")
add_custom_command(OUTPUT "${marked}"
    COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/instrument.py"
        "${renderer}/glass_renderer.cpp" "${marked}"
    DEPENDS instrument.py "${renderer}/glass_renderer.cpp" VERBATIM)
set(views "${CMAKE_CURRENT_BINARY_DIR}/marked_widgets.cpp")
set(widget_src "${PROJECT_SOURCE_DIR}/native/e15/i/widgets.cpp")
add_custom_command(OUTPUT "${views}"
    COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/instrument.py"
        "${widget_src}" "${views}"
    DEPENDS instrument.py "${widget_src}" VERBATIM)
vitra_register_test(i9 p stages stages.cpp "${marked}" "${views}")
add_dependencies(vitra_i9_p_stages vg_shaders)
target_include_directories(vitra_i9_p_stages PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}/native" "${PROJECT_SOURCE_DIR}/native/capture"
    "${renderer}" "${CMAKE_BINARY_DIR}/native/glass/shaders" "${PROJECT_SOURCE_DIR}/native/e15/i")
target_link_libraries(vitra_i9_p_stages PRIVATE vitra_host vitra_synthetic)
set_tests_properties(i9.p.stages PROPERTIES TIMEOUT 130 RUN_SERIAL TRUE
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}" FIXTURES_SETUP i91_load)
add_test(NAME i9.p.evidence COMMAND Python3::Interpreter -B -X utf8
    "${CMAKE_CURRENT_SOURCE_DIR}/evidence.py" "${obs_dir}")
set_tests_properties(i9.p.evidence PROPERTIES LABELS "i9;i9.p" TIMEOUT 30 FIXTURES_REQUIRED i91_load)
