cmake_minimum_required(VERSION 3.25)
project(Vitra VERSION 0.1.0 LANGUAGES CXX)

if(NOT MSVC OR NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    message(FATAL_ERROR "Vitra requires an x64 MSVC toolchain. Use -G \"Visual Studio 17 2022\" -A x64.")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_compile_options(/W4 /permissive- /utf-8 /guard:cf)
add_link_options(/GUARD:CF /CETCOMPAT)

add_subdirectory(native/glass)

include(CTest)
if(BUILD_TESTING)
    add_executable(vitra_warp_tests tests/warp_glass.cpp)
    target_link_libraries(vitra_warp_tests PRIVATE vitra_glass)
    add_test(NAME glass.warp COMMAND vitra_warp_tests)
    set_tests_properties(glass.warp PROPERTIES TIMEOUT 60)
endif()
