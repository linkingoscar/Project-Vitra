set(g_dir "${PROJECT_SOURCE_DIR}/native/e15/g")
set(g_views "${g_dir}/time_view.cpp" "${g_dir}/paint.cpp")

vitra_e15_test(g time time.cpp ${g_views})
vitra_e15_test(g views views.cpp ${g_views} "${g_dir}/layers.cpp")
target_link_libraries(vitra_e15_g_views PRIVATE vitra_host vitra_synthetic)
set_tests_properties(e15.g.views PROPERTIES RUN_SERIAL TRUE)

set(g_layers "${g_dir}/layers.cpp" "${g_dir}/timing.cpp")
vitra_e15_test(g layers layers.cpp ${g_layers})
vitra_e15_test(g pixels pixels.cpp ${g_layers})
set_tests_properties(e15.g.pixels PROPERTIES RUN_SERIAL TRUE)
