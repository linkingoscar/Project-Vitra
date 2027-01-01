vitra_line_test(w paging paging.cpp)
vitra_line_test(w flight flight.cpp)
target_link_libraries(vitra_e13_w_flight PRIVATE vitra_host vitra_synthetic)

# Catalog excludes windows in its own process. Reuse its isolated test owner.
vitra_line_test(w recipient recipient.cpp)
target_link_libraries(vitra_e13_w_recipient PRIVATE vitra_host vitra_synthetic)
add_dependencies(vitra_e13_w_recipient vitra_dock_catalog)
target_compile_definitions(vitra_e13_w_recipient PRIVATE "VITRA_CATALOG_FIXTURE=L\"$<TARGET_FILE:vitra_dock_catalog>\"")
set_tests_properties(e13.w.recipient PROPERTIES RUN_SERIAL TRUE)
