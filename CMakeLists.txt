cmake_minimum_required(VERSION 3.25)
project(Vitra VERSION 0.1.0 LANGUAGES CXX)

if(NOT MSVC OR NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    message(FATAL_ERROR "Vitra requires an x64 MSVC toolchain. Use -G \"Visual Studio 17 2022\" -A x64.")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/W4;/utf-8;/guard:cf>"
    "$<$<COMPILE_LANGUAGE:CXX>:/permissive->")
add_link_options(/GUARD:CF /CETCOMPAT)

add_subdirectory(native/glass)

enable_language(RC)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_library(vitra_scene STATIC native/host/backdrop.cpp native/host/chrome.cpp native/host/lens.cpp)
target_include_directories(vitra_scene PUBLIC native/host)
target_link_libraries(vitra_scene PUBLIC vitra_glass gdi32 user32)

set(icon "${CMAKE_CURRENT_BINARY_DIR}/vitra.ico")
add_custom_command(OUTPUT "${icon}"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/native/host/make_icon.py" "${icon}"
    DEPENDS native/host/make_icon.py VERBATIM)
add_custom_target(vitra_icon DEPENDS "${icon}")
function(vitra_app name)
    add_executable(${name} WIN32 ${ARGN} native/host/demo.rc native/host/demo.manifest)
    add_dependencies(${name} vitra_icon)
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" third-party/atrium native/capture)
    target_link_libraries(${name} PRIVATE vitra_scene dwmapi uxtheme)
endfunction()

vitra_app(VitraGlassDemo native/host/main.cpp native/host/compositor.cpp)
target_compile_definitions(VitraGlassDemo PRIVATE VITRA_GRID_DEMO)

add_library(vitra_capture STATIC native/capture/monitor.cpp)
target_link_libraries(vitra_capture PRIVATE vitra_glass windowsapp)
add_library(vitra_desktop STATIC native/host/desktop_session.cpp
    native/host/desktop_chrome.cpp)
target_include_directories(vitra_desktop PRIVATE native/capture)
target_link_libraries(vitra_desktop PUBLIC vitra_scene wtsapi32 uxtheme)
vitra_app(VitraGlass native/host/desktop.cpp native/host/desktop_prompt.cpp)
target_link_libraries(VitraGlass PRIVATE vitra_desktop vitra_capture)

include(CTest)
if(BUILD_TESTING)
    # Compile identical layout assertions in both languages without linking a host.
    enable_language(C)
    configure_file(tests/abi_layout.c abi_layout_cpp.cpp COPYONLY)
    add_library(vitra_abi_layout OBJECT tests/abi_layout.c "${CMAKE_CURRENT_BINARY_DIR}/abi_layout_cpp.cpp")
    target_include_directories(vitra_abi_layout PRIVATE abi)
    set_target_properties(vitra_abi_layout PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)

    add_executable(vitra_warp_tests tests/warp_glass.cpp)
    target_link_libraries(vitra_warp_tests PRIVATE vitra_glass)
    add_test(NAME glass.warp COMMAND vitra_warp_tests)
    set_tests_properties(glass.warp PROPERTIES TIMEOUT 60)

    foreach(test IN ITEMS geometry demo_preview demo_window)
        add_executable(vitra_${test} tests/${test}.cpp)
        target_link_libraries(vitra_${test} PRIVATE vitra_scene)
    endforeach()
    add_dependencies(vitra_demo_window VitraGlassDemo)
    target_link_libraries(vitra_demo_preview PRIVATE vitra_desktop)
    add_test(NAME demo.geometry COMMAND vitra_geometry)
    add_test(NAME demo.preview COMMAND vitra_demo_preview)
    add_test(NAME demo.window COMMAND vitra_demo_window "$<TARGET_FILE:VitraGlassDemo>" solid)
    add_test(NAME demo.composition COMMAND vitra_demo_window "$<TARGET_FILE:VitraGlassDemo>" composition)
    set_tests_properties(demo.geometry demo.preview demo.window demo.composition PROPERTIES TIMEOUT 45)

    # The host accepting test consent is never linked to the real WGC adapter.
    vitra_app(VitraGlassSynthetic native/host/desktop.cpp tests/synthetic_monitor.cpp)
    target_link_libraries(VitraGlassSynthetic PRIVATE vitra_desktop)
    add_executable(vitra_desktop_pixels tests/desktop_pixels.cpp)
    target_include_directories(vitra_desktop_pixels PRIVATE native/capture)
    target_link_libraries(vitra_desktop_pixels PRIVATE vitra_scene)
    add_executable(vitra_desktop_window tests/desktop_window.cpp)
    add_dependencies(vitra_desktop_window VitraGlass VitraGlassSynthetic)
    target_link_libraries(vitra_desktop_window PRIVATE vitra_scene)
    add_test(NAME desktop.pixels COMMAND vitra_desktop_pixels)
    add_test(NAME desktop.window COMMAND vitra_desktop_window
        "$<TARGET_FILE:VitraGlass>" "$<TARGET_FILE:VitraGlassSynthetic>")
    set_tests_properties(desktop.pixels desktop.window PROPERTIES TIMEOUT 45)
    add_executable(vitra_wgc_window tests/wgc_window.cpp native/capture/monitor.cpp)
    target_compile_definitions(vitra_wgc_window PRIVATE VITRA_WGC_TEST_WINDOW)
    target_include_directories(vitra_wgc_window PRIVATE native/capture)
    target_link_libraries(vitra_wgc_window PRIVATE vitra_glass windowsapp d3d11 user32 gdi32)
    add_test(NAME desktop.wgc_window COMMAND vitra_wgc_window)
    set_tests_properties(desktop.wgc_window PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)
endif()
