vitra_register_test(i9 i contracts contracts.cpp)
target_include_directories(vitra_i9_i_contracts PRIVATE "${PROJECT_SOURCE_DIR}/native")
add_test(NAME i9.p.registry COMMAND Python3::Interpreter -B -X utf8
    "${CMAKE_CURRENT_SOURCE_DIR}/registry.py" self-test)
set_tests_properties(i9.p.registry PROPERTIES LABELS "i9;i9.p" TIMEOUT 30)
