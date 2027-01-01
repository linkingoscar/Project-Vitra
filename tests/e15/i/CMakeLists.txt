vitra_e15_test(i contracts contracts.cpp)
vitra_e15_test(i shell shell.cpp)
set_tests_properties(e15.i.shell PROPERTIES RUN_SERIAL TRUE)
add_executable(vitra_e15_i_instance instance.cpp)
target_link_libraries(vitra_e15_i_instance PRIVATE vitra_scene)
add_test(NAME e15.i.instance COMMAND vitra_e15_i_instance
    "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe")
set_tests_properties(e15.i.instance PROPERTIES LABELS "e15;e15.i" RUN_SERIAL TRUE TIMEOUT 75)
