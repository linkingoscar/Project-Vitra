add_executable(vitra_i9_p_visual visual.cpp)
target_link_libraries(vitra_i9_p_visual PRIVATE vitra_desktop advapi32)
add_test(NAME i9.p.visual COMMAND Python3::Interpreter -B -X utf8
    "${CMAKE_CURRENT_SOURCE_DIR}/observe.py"
    "$<TARGET_FILE:vitra_i9_p_visual>" "${CMAKE_BINARY_DIR}/i9-visual"
    "${VITRA_SOURCE_REVISION}" "$<CONFIG>")
set_tests_properties(i9.p.visual PROPERTIES LABELS "i9;i9.p" RUN_SERIAL TRUE TIMEOUT 150)
