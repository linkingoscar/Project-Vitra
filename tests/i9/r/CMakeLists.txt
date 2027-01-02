# Exactly one host archive is linked per Cargo feature. Keep the source list in
# the production target. Only the synthetic archive has a fixture entry point.
get_target_property(host_sources vitra_host SOURCES)
list(TRANSFORM host_sources PREPEND "${PROJECT_SOURCE_DIR}/" REGEX "^[^/$]")
get_target_property(host_links vitra_host LINK_LIBRARIES)
add_library(vitra_synthetic_host STATIC ${host_sources} entry.cpp)
target_include_directories(vitra_synthetic_host PRIVATE "${PROJECT_SOURCE_DIR}/native")
target_link_libraries(vitra_synthetic_host PUBLIC ${host_links})
target_compile_definitions(vitra_synthetic_host PRIVATE VITRA_GUARD_FIXTURE)

add_executable(vitra_i9_r_recovery recovery.cpp)
target_include_directories(vitra_i9_r_recovery PRIVATE "${PROJECT_SOURCE_DIR}/native")
target_compile_definitions(vitra_i9_r_recovery PRIVATE VITRA_GUARD_FIXTURE)
target_link_libraries(vitra_i9_r_recovery PRIVATE vitra_scene crypt32 advapi32)
add_test(NAME i9.r.recovery COMMAND vitra_i9_r_recovery
    "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe")
set_tests_properties(i9.r.recovery PROPERTIES LABELS "i9;i9.r" RUN_SERIAL TRUE TIMEOUT 90)
