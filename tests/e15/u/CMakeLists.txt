add_library(vitra_e15_u_controls STATIC
    ../../../native/e15/u/experience.cpp
    ../../../native/e15/u/window.cpp)
target_include_directories(vitra_e15_u_controls PRIVATE "${PROJECT_SOURCE_DIR}/native")
target_link_libraries(vitra_e15_u_controls PRIVATE vitra_scene comctl32)

foreach(scenario IN ITEMS surfaces commands integration onboarding)
    vitra_e15_test(u ${scenario} ${scenario}.cpp)
    target_link_libraries(vitra_e15_u_${scenario} PRIVATE vitra_e15_u_controls vitra_host vitra_synthetic)
    set_tests_properties(e15.u.${scenario} PROPERTIES RUN_SERIAL TRUE)
endforeach()

vitra_e15_test(u dock_move dock_move.cpp)
