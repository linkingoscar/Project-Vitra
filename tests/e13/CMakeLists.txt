# Each line owns its CMakeLists.txt and the sources of its test targets.
function(vitra_line_test line scenario)
    if(NOT line MATCHES "^(i|w|l|s|r)$")
        message(FATAL_ERROR "Use an E13 line")
    endif()
    vitra_register_test(e13 "${line}" "${scenario}" ${ARGN})
endfunction()

add_subdirectory(i)
foreach(line IN ITEMS w l s r)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${line}/CMakeLists.txt")
        add_subdirectory(${line})
    endif()
endforeach()
