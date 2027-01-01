foreach(scenario IN ITEMS surfaces commands integration onboarding)
    vitra_e15_test(u ${scenario} ${scenario}.cpp)
    target_link_libraries(vitra_e15_u_${scenario} PRIVATE vitra_host vitra_synthetic)
    set_tests_properties(e15.u.${scenario} PROPERTIES RUN_SERIAL TRUE)
endforeach()

vitra_e15_test(u dock_move dock_move.cpp)
