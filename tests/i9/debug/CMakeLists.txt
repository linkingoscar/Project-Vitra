option(VITRA_I91_DEBUG "Build isolated WARP debug-layer diagnostics" OFF)
if(NOT VITRA_I91_DEBUG)
    return()
endif()

# Not registered in ordinary CTest or linked into either product.
add_executable(vitra_i9_debug debug.cpp)
target_include_directories(vitra_i9_debug PRIVATE "${PROJECT_SOURCE_DIR}/native/capture")
target_link_libraries(vitra_i9_debug PRIVATE vitra_scene d3d11 dxgi dxguid)
set_target_properties(vitra_i9_debug PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
