set(clock_dir "${PROJECT_SOURCE_DIR}/native/widgets/clock")
add_executable(VitraClockSample WIN32 "${clock_dir}/main.cpp" "${clock_dir}/clock.cpp")
target_link_libraries(VitraClockSample PRIVATE vitra_modules gdi32 shcore)

vitra_line_test(r clock clock_test.cpp "${clock_dir}/clock.cpp")
target_include_directories(vitra_e13_r_clock PRIVATE "${clock_dir}")
target_link_libraries(vitra_e13_r_clock PRIVATE shcore)
set_tests_properties(e13.r.clock PROPERTIES RUN_SERIAL TRUE)
