vitra_e15_test(p trace trace.cpp)
target_link_libraries(vitra_e15_p_trace PRIVATE advapi32)
vitra_e15_test(p matrix matrix.cpp)
target_include_directories(vitra_e15_p_matrix PRIVATE "${PROJECT_SOURCE_DIR}/native/capture")
target_link_libraries(vitra_e15_p_matrix PRIVATE advapi32)
set_tests_properties(e15.p.matrix PROPERTIES RUN_SERIAL TRUE TIMEOUT 300)
vitra_e15_test(p load load.cpp)
target_link_libraries(vitra_e15_p_load PRIVATE vitra_host vitra_synthetic psapi)
set_tests_properties(e15.p.load PROPERTIES RUN_SERIAL TRUE)
add_test(NAME e15.p.compare COMMAND Python3::Interpreter -B -X utf8
    "${CMAKE_CURRENT_SOURCE_DIR}/compare.py" --config "$<CONFIG>"
    --matrix "$<TARGET_FILE:vitra_e15_p_matrix>")
set_tests_properties(e15.p.compare PROPERTIES LABELS "e15;e15.p" RUN_SERIAL TRUE TIMEOUT 240)
add_test(NAME e15.p.widgets COMMAND "$<TARGET_FILE:vitra_e15_i_widgets>" --events)
set_tests_properties(e15.p.widgets PROPERTIES LABELS "e15;e15.p" RUN_SERIAL TRUE TIMEOUT 45)
set_tests_properties(e15.p.trace e15.p.matrix e15.p.load e15.p.compare e15.p.widgets
    PROPERTIES FIXTURES_SETUP p_measurements)

add_test(NAME e15.p.budget COMMAND Python3::Interpreter -B -X utf8
    "${CMAKE_CURRENT_SOURCE_DIR}/test_budget.py")
add_test(NAME e15.p.report COMMAND Python3::Interpreter -B -X utf8
    "${CMAKE_CURRENT_SOURCE_DIR}/report.py" --config "$<CONFIG>"
    --perf "$<TARGET_FILE:vitra_perf>" --events widget-events.json)
set_tests_properties(e15.p.budget e15.p.report PROPERTIES LABELS "e15;e15.p" TIMEOUT 90)
set_tests_properties(e15.p.report PROPERTIES RUN_SERIAL TRUE FIXTURES_REQUIRED p_measurements)
