cmake_minimum_required(VERSION 3.25)
project(Vitra VERSION 0.1.0 LANGUAGES CXX)

if(NOT MSVC OR NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    message(FATAL_ERROR "Vitra requires an x64 MSVC toolchain. Use -G \"Visual Studio 17 2022\" -A x64.")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/W4;/utf-8;/guard:cf>"
    "$<$<COMPILE_LANGUAGE:CXX>:/permissive->")
add_link_options(/GUARD:CF /CETCOMPAT)

# Opt in only on isolated CI builds. Never reuse a diagnostic directory for
# portable packages, Rust linkage, or the Release performance comparison.
option(VITRA_I91_ASAN "Instrument the native synthetic test targets" OFF)
option(VITRA_I91_ANALYZE "Analyze the ABI, session and cache boundaries" OFF)
if(VITRA_I91_ASAN)
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/fsanitize=address;/Zi>")
    add_link_options(/INCREMENTAL:NO /DEBUG:FULL)
elseif(VITRA_I91_ANALYZE)
    set_property(SOURCE native/host/desktop_session.cpp native/host/host.cpp
        native/capture/damage.cpp tests/desktop_damage.cpp tests/host_abi.cpp
        APPEND PROPERTY COMPILE_OPTIONS /analyze /analyze:external-)
endif()

add_subdirectory(native/glass)

# Header-only algorithms. Consumers decide which policies to enable.
add_library(vitra_modules INTERFACE)
target_include_directories(vitra_modules INTERFACE native/modules)
target_compile_definitions(vitra_modules INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_link_libraries(vitra_modules INTERFACE user32)

enable_language(RC)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_library(vitra_scene STATIC native/host/backdrop.cpp native/host/chrome.cpp native/host/lens.cpp
    native/dock/art.cpp native/dock/icons.cpp native/dock/launch.cpp native/dock/app_index.cpp)
target_include_directories(vitra_scene PUBLIC native/host native/dock abi third-party/atrium-dock/native/core)
target_link_libraries(vitra_scene PUBLIC vitra_modules vitra_glass gdi32 gdiplus user32 ole32 shell32 uuid propsys)

set(icon "${CMAKE_CURRENT_BINARY_DIR}/vitra.ico")
add_custom_command(OUTPUT "${icon}"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/native/host/make_icon.py" "${icon}"
    DEPENDS native/host/make_icon.py VERBATIM)
add_custom_target(vitra_icon DEPENDS "${icon}")

# Use distinct names so the root LICENSE can never shadow Atrium's notice.
set(notices "${CMAKE_CURRENT_BINARY_DIR}/notices")
configure_file(LICENSE "${notices}/Vitra-AGPL.txt" COPYONLY)
configure_file(NOTICES.md "${notices}/NOTICES.md" COPYONLY)
configure_file(third-party/atrium/LICENSE "${notices}/Atrium-LICENSE.txt" COPYONLY)
foreach(project IN ITEMS MacDock Lumedesktop ZenDesktop)
    configure_file(third-party/licenses/${project}.txt "${notices}/${project}-LICENSE.txt" COPYONLY)
endforeach()
set(VITRA_SOURCE_REVISION "" CACHE STRING "Commit used for the source archive")
configure_file(native/host/SOURCE.txt.in "${notices}/SOURCE.txt" @ONLY)
file(GLOB notice_files "${notices}/*")
set_property(SOURCE native/host/demo.rc APPEND PROPERTY OBJECT_DEPENDS "${notice_files}")
function(vitra_app name)
    add_executable(${name} WIN32 ${ARGN} native/host/demo.rc native/host/demo.manifest)
    add_dependencies(${name} vitra_icon)
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${notices}" native/capture)
    target_link_libraries(${name} PRIVATE vitra_scene dwmapi uxtheme)
endfunction()

vitra_app(VitraGlassDemo native/host/main.cpp native/host/compositor.cpp)
target_compile_definitions(VitraGlassDemo PRIVATE VITRA_GRID_DEMO)

add_library(vitra_capture STATIC native/capture/monitor.cpp native/host/desktop_prompt.cpp)
target_include_directories(vitra_capture PRIVATE abi)
if(CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION VERSION_GREATER_EQUAL "10.0.26100.0")
    set_source_files_properties(native/capture/monitor.cpp PROPERTIES COMPILE_DEFINITIONS VITRA_WGC_DAMAGE)
endif()
target_link_libraries(vitra_capture PRIVATE vitra_glass windowsapp)
add_library(vitra_desktop STATIC native/host/desktop_session.cpp native/capture/damage.cpp
    native/host/desktop_chrome.cpp native/e15/g/layers.cpp)
target_include_directories(vitra_desktop PRIVATE native/capture native)
target_link_libraries(vitra_desktop PUBLIC vitra_scene wtsapi32 uxtheme)
add_library(vitra_host STATIC native/host/host.cpp native/host/desktop.cpp native/host/dock_visibility.cpp
    native/e15/i/instance.cpp
    native/e15/i/desktop_runtime.cpp native/e15/i/widgets.cpp native/e15/i/shell_manager.cpp
    native/e15/g/time_view.cpp native/e15/g/paint.cpp native/e15/g/timing.cpp
    native/e15/u/experience.cpp native/e15/u/window.cpp
    native/e15/r/editor.cpp native/e15/r/window.cpp
    native/host/material_editor.cpp
    native/dock/bar.cpp native/dock/launcher.cpp native/dock/menu.cpp native/dock/catalog.cpp
    native/dock/icon_pack.cpp native/dock/window_effects.cpp native/dock/displays.cpp
    native/dock/display_profile.cpp native/dock/pin_tools.cpp native/dock/launcher/search_bridge.cpp
    native/dock/drop.cpp native/dock/tray.cpp native/dock/window_events.cpp
    native/dock/tray_organizer.cpp native/dock/tray_explorer.cpp)
target_include_directories(vitra_host PRIVATE native)
target_link_libraries(vitra_host PUBLIC vitra_desktop crypt32 gdiplus shell32 uuid shlwapi shcore comctl32 dwmapi advapi32 ole32 oleaut32 propsys)

# Cargo links a separate version resource per GUI app, sharing the icon and license.
get_filename_component(sdk_bin "${VG_FXC}" DIRECTORY)
set(sdk_include "${sdk_bin}/../../../Include/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
set(app_res "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/vitra.res")
set(dock_res "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/dock.res")
set(rc_args /nologo /i "${sdk_include}/um" /i "${sdk_include}/shared"
    /i "${CMAKE_CURRENT_BINARY_DIR}" /i "${notices}")
add_custom_command(OUTPUT "${app_res}" "${dock_res}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>"
    COMMAND "${sdk_bin}/rc.exe" ${rc_args} /fo "${app_res}" "${PROJECT_SOURCE_DIR}/native/host/demo.rc"
    COMMAND "${sdk_bin}/rc.exe" ${rc_args} /d VITRA_DOCK /fo "${dock_res}" "${PROJECT_SOURCE_DIR}/native/host/demo.rc"
    DEPENDS vitra_icon "${icon}" native/host/demo.rc ${notice_files}
    VERBATIM)
add_custom_target(vitra_res ALL DEPENDS "${app_res}" "${dock_res}")

include(CTest)
if(BUILD_TESTING)
    foreach(module IN ITEMS motion lume zen)
        add_executable(vitra_modules_${module} tests/modules_${module}.cpp)
        target_link_libraries(vitra_modules_${module} PRIVATE vitra_modules)
        add_test(NAME modules.${module} COMMAND vitra_modules_${module})
        set_tests_properties(modules.${module} PROPERTIES TIMEOUT 30)
    endforeach()
    target_link_libraries(vitra_modules_lume PRIVATE dwmapi)
    # Keep the independently compiled C/C++ layout assertions.
    enable_language(C)
    configure_file(tests/abi_layout.c abi_layout_cpp.cpp COPYONLY)
    add_library(vitra_abi_layout OBJECT tests/abi_layout.c "${CMAKE_CURRENT_BINARY_DIR}/abi_layout_cpp.cpp")
    target_include_directories(vitra_abi_layout PRIVATE abi)
    set_target_properties(vitra_abi_layout PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)

    add_executable(vitra_warp_tests tests/warp_glass.cpp)
    target_link_libraries(vitra_warp_tests PRIVATE vitra_glass)
    add_test(NAME glass.warp COMMAND vitra_warp_tests)
    set_tests_properties(glass.warp PROPERTIES TIMEOUT 60)

    foreach(test IN ITEMS geometry demo_preview demo_window dock_preview dock_window dock_layout dock_icons dock_launch dock_index)
        add_executable(vitra_${test} tests/${test}.cpp)
        target_link_libraries(vitra_${test} PRIVATE vitra_scene)
    endforeach()
    add_dependencies(vitra_demo_window VitraGlassDemo)
    target_link_libraries(vitra_dock_preview PRIVATE advapi32)
    target_link_libraries(vitra_demo_preview PRIVATE vitra_desktop)
    add_test(NAME demo.geometry COMMAND vitra_geometry)
    add_test(NAME demo.preview COMMAND vitra_demo_preview)
    add_test(NAME demo.window COMMAND vitra_demo_window "$<TARGET_FILE:VitraGlassDemo>" solid)
    add_test(NAME demo.composition COMMAND vitra_demo_window "$<TARGET_FILE:VitraGlassDemo>" composition)
    set_tests_properties(demo.geometry demo.preview demo.window demo.composition PROPERTIES TIMEOUT 45)

    # Compile the launcher fixture separately so its redirection never enters vitra_host.
    add_executable(vitra_dock_catalog tests/dock_catalog.cpp native/dock/catalog.cpp)
    target_compile_definitions(vitra_dock_catalog PRIVATE VITRA_DOCK_CATALOG_TEST)
    target_link_libraries(vitra_dock_catalog PRIVATE vitra_scene ole32 shell32 uuid dwmapi user32 propsys)
    add_test(NAME dock.preview COMMAND vitra_dock_preview)
    add_test(NAME dock.layout COMMAND vitra_dock_layout)
    add_test(NAME dock.icons COMMAND vitra_dock_icons)
    add_test(NAME dock.launch COMMAND vitra_dock_launch)
    add_test(NAME dock.index COMMAND vitra_dock_index)
    foreach(feature IN ITEMS menu drop tray events)
        add_executable(vitra_dock_${feature} tests/dock_${feature}.cpp)
        target_link_libraries(vitra_dock_${feature} PRIVATE vitra_host)
        add_test(NAME dock.${feature} COMMAND vitra_dock_${feature})
        set_tests_properties(dock.${feature} PROPERTIES RUN_SERIAL TRUE TIMEOUT 45)
    endforeach()
    set_tests_properties(dock.launch dock.index PROPERTIES RUN_SERIAL TRUE TIMEOUT 45)
    set_tests_properties(dock.layout dock.icons PROPERTIES TIMEOUT 30)
    add_test(NAME dock.catalog COMMAND vitra_dock_catalog)
    add_executable(vitra_dock_profile tests/dock_profile.cpp native/dock/catalog.cpp)
    target_link_libraries(vitra_dock_profile PRIVATE vitra_scene ole32 shell32 uuid dwmapi user32 propsys)
    add_test(NAME dock.profile COMMAND vitra_dock_profile)
    set_tests_properties(dock.profile PROPERTIES RUN_SERIAL TRUE TIMEOUT 45)
    add_test(NAME dock.window COMMAND vitra_dock_window
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDock.exe"
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe")
    add_test(NAME dock.repair COMMAND vitra_dock_window --repair
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe")
    set_tests_properties(dock.repair PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)
    add_test(NAME dock.grid COMMAND vitra_dock_window --grid
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe")
    set_tests_properties(dock.grid PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)
    add_executable(vitra_dock_cycle tests/dock_cycle.cpp)
    target_include_directories(vitra_dock_cycle PRIVATE native/capture)
    target_link_libraries(vitra_dock_cycle PRIVATE vitra_scene crypt32 ole32 oleacc oleaut32 shell32 uuid propsys dwmapi)
    add_test(NAME dock.cycle COMMAND vitra_dock_cycle "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe")
    set_tests_properties(dock.cycle PROPERTIES RUN_SERIAL TRUE TIMEOUT 90)
    set_tests_properties(dock.preview PROPERTIES TIMEOUT 45)
    set_tests_properties(dock.catalog dock.window PROPERTIES RUN_SERIAL TRUE TIMEOUT 45)

    # Test consent and synthetic frames are one inseparable link-time replacement.
    add_library(vitra_synthetic STATIC tests/synthetic_monitor.cpp)
    target_include_directories(vitra_synthetic PRIVATE native/capture)
    target_link_libraries(vitra_synthetic PRIVATE vitra_scene)
    add_executable(vitra_host_tests tests/host_abi.cpp)
    target_link_libraries(vitra_host_tests PRIVATE vitra_host vitra_synthetic)
    add_test(NAME host.protocol COMMAND vitra_host_tests)
    add_executable(vitra_desktop_pixels tests/desktop_pixels.cpp)
    target_include_directories(vitra_desktop_pixels PRIVATE native/capture)
    target_link_libraries(vitra_desktop_pixels PRIVATE vitra_scene)
    add_executable(vitra_desktop_window tests/desktop_window.cpp)
    target_link_libraries(vitra_desktop_window PRIVATE vitra_scene)
    add_test(NAME desktop.pixels COMMAND vitra_desktop_pixels)
    add_executable(vitra_desktop_damage tests/desktop_damage.cpp)
    target_include_directories(vitra_desktop_damage PRIVATE native/capture)
    target_link_libraries(vitra_desktop_damage PRIVATE vitra_scene)
    add_test(NAME desktop.damage COMMAND vitra_desktop_damage)
    set_tests_properties(desktop.damage PROPERTIES TIMEOUT 45)
    add_test(NAME desktop.window COMMAND vitra_desktop_window
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraGlass.exe"
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraGlassSynthetic.exe")
    set_tests_properties(desktop.pixels desktop.window host.protocol PROPERTIES TIMEOUT 45)
    # Link only the production region policy and its stateless dispatch.
    # The dedicated test capture implementation rejects any foreign HWND.
    set(window_policy "${CMAKE_BINARY_DIR}/i91_window_policy.lib")
    add_custom_command(OUTPUT "${window_policy}"
        COMMAND rustc --edition=2021 --crate-type=staticlib --target=x86_64-pc-windows-msvc
            -Ctarget-feature=+crt-static -Ccontrol-flow-guard=yes -Copt-level=2
            "${PROJECT_SOURCE_DIR}/tests/i9/window_policy.rs" -o "${window_policy}"
        DEPENDS tests/i9/window_policy.rs crates/vitra-core/src/positioning.rs
            crates/vitra-core/src/regions.rs crates/vitra-sys/src/damage.rs VERBATIM)
    add_custom_target(vitra_window_policy DEPENDS "${window_policy}")
    add_executable(vitra_wgc_window tests/wgc_window.cpp native/capture/monitor.cpp native/capture/damage.cpp)
    add_dependencies(vitra_wgc_window vitra_window_policy)
    target_compile_definitions(vitra_wgc_window PRIVATE VITRA_WGC_TEST_WINDOW)
    target_include_directories(vitra_wgc_window PRIVATE native/capture native/host abi)
    target_link_libraries(vitra_wgc_window PRIVATE vitra_glass windowsapp d3d11 user32 gdi32 ole32
        "${window_policy}" advapi32 bcrypt ntdll userenv ws2_32 shell32 dwmapi)
    add_test(NAME desktop.wgc_window COMMAND vitra_wgc_window)
    add_test(NAME i9.p.wgc COMMAND vitra_wgc_window --multi)
    set_tests_properties(i9.p.wgc PROPERTIES LABELS "i9;i9.p" RUN_SERIAL TRUE TIMEOUT 65)
    add_executable(vitra_material_window tests/material_window.cpp)
    target_link_libraries(vitra_material_window PRIVATE vitra_scene comctl32)
    add_test(NAME material.window COMMAND vitra_material_window
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe"
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraGlassSynthetic.exe"
        "${CMAKE_BINARY_DIR}/material-preview.bmp"
        "${CMAKE_BINARY_DIR}/settings-preview.bmp")
    set_tests_properties(material.window PROPERTIES RUN_SERIAL TRUE TIMEOUT 120)
    add_test(NAME desktop.recovery COMMAND vitra_material_window
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe" --recovery)
    set_tests_properties(desktop.recovery PROPERTIES RUN_SERIAL TRUE TIMEOUT 180)
    add_executable(vitra_perf tests/perf.cpp)
    target_link_libraries(vitra_perf PRIVATE vitra_modules psapi dxgi version)
    add_test(NAME dock.performance COMMAND vitra_perf
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe" --smoke)
    set_tests_properties(dock.performance PROPERTIES RUN_SERIAL TRUE TIMEOUT 65)
    add_executable(vitra_launcher tests/launcher.cpp)
    target_link_libraries(vitra_launcher PRIVATE vitra_host vitra_synthetic)
    add_test(NAME dock.launcher COMMAND vitra_launcher)
    add_executable(vitra_effects tests/window_effects.cpp)
    target_link_libraries(vitra_effects PRIVATE vitra_host vitra_synthetic)
    add_test(NAME dock.effects COMMAND vitra_effects)
    set_tests_properties(dock.launcher dock.effects PROPERTIES RUN_SERIAL TRUE TIMEOUT 45)
    add_executable(vitra_displays tests/displays.cpp)
    target_link_libraries(vitra_displays PRIVATE vitra_host vitra_synthetic)
    add_test(NAME dock.displays COMMAND vitra_displays)
    add_test(NAME dock.session COMMAND vitra_material_window
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe" --session)
    set_tests_properties(dock.session PROPERTIES RUN_SERIAL TRUE TIMEOUT 90)
    set_tests_properties(dock.displays PROPERTIES RUN_SERIAL TRUE TIMEOUT 90)
    add_test(NAME dock.static_edge COMMAND vitra_material_window
        "${CMAKE_BINARY_DIR}/$<CONFIG>/VitraDockSynthetic.exe" --static-edge)
    set_tests_properties(dock.static_edge PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)
    add_executable(vitra_dock_4k tests/dock_4k.cpp)
    target_include_directories(vitra_dock_4k PRIVATE native/capture)
    target_link_libraries(vitra_dock_4k PRIVATE vitra_scene advapi32)
    add_test(NAME dock.4k COMMAND vitra_dock_4k)
    set_tests_properties(dock.4k PROPERTIES RUN_SERIAL TRUE TIMEOUT 90)
    set_tests_properties(desktop.wgc_window PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)
    set_tests_properties(demo.window demo.composition desktop.window desktop.wgc_window host.protocol
        PROPERTIES RUN_SERIAL TRUE)
    include(tests/line_test.cmake)
    add_subdirectory(tests/e13)
    add_subdirectory(tests/e15)
    add_subdirectory(tests/i9)
    # Reading a sealed profile pulls in display preflight. These standalone
    # tests use the same link-time source as the other host fixtures.
    foreach(fixture IN ITEMS vitra_e13_i_layout vitra_e13_l_layout vitra_e13_s_icons)
        if(TARGET ${fixture})
            target_link_libraries(${fixture} PRIVATE vitra_synthetic)
        endif()
    endforeach()
endif()
