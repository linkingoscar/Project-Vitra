vitra_register_test(i9 i contracts contracts.cpp)
target_include_directories(vitra_i9_i_contracts PRIVATE "${PROJECT_SOURCE_DIR}/native")
add_test(NAME i9.p.registry COMMAND Python3::Interpreter -B -X utf8
    "${CMAKE_CURRENT_SOURCE_DIR}/registry.py" self-test)
set_tests_properties(i9.p.registry PROPERTIES LABELS "i9;i9.p" TIMEOUT 30)
add_test(NAME i9.r.stop COMMAND vitra_e15_i_desktop
    "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe" --stop)
set_tests_properties(i9.r.stop PROPERTIES LABELS "i9;i9.r" RUN_SERIAL TRUE TIMEOUT 45)
vitra_register_test(i9 r replay replay.cpp)
target_link_libraries(vitra_i9_r_replay PRIVATE vitra_host vitra_synthetic)
set_tests_properties(i9.r.replay PROPERTIES WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")
add_test(NAME i9.p.pairs COMMAND Python3::Interpreter -B -X utf8
    "${PROJECT_SOURCE_DIR}/tests/e15/p/test_pairs.py")
set_tests_properties(i9.p.pairs PROPERTIES LABELS "i9;i9.p" TIMEOUT 30)
add_subdirectory(p/visual)
add_subdirectory(p)
add_subdirectory(r)
add_subdirectory(debug)
