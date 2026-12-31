# Stack and icon changes can land independently.
foreach(scenario IN ITEMS stack icons)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${scenario}.cpp")
        vitra_line_test(s ${scenario} ${scenario}.cpp)
    endif()
endforeach()
if(TARGET vitra_e13_s_icons)
    target_link_libraries(vitra_e13_s_icons PRIVATE vitra_host)
endif()
