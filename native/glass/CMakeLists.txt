set(atrium_core "${PROJECT_SOURCE_DIR}/third-party/atrium/native/core")
set(shader_dir "${atrium_core}/render/shaders")
set(generated_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${generated_dir}")

# Visual Studio picks a Windows SDK even outside a developer command prompt.
find_program(VG_FXC NAMES fxc.exe
    HINTS
        "[HKEY_LOCAL_MACHINE/SOFTWARE/Microsoft/Windows Kits/Installed Roots;KitsRoot10]/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
        "$ENV{WindowsSdkVerBinPath}/x64"
        "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
    REQUIRED)
message(STATUS "HLSL compiler: ${VG_FXC}")

function(vg_shader source entry profile symbol header)
    set(input "${shader_dir}/${source}")
    set(output "${generated_dir}/${header}")
    add_custom_command(
        OUTPUT "${output}"
        COMMAND "${VG_FXC}" /nologo /O3 /WX /T ${profile} /E ${entry}
                /Vn ${symbol} /Fh "${output}" "${input}"
        DEPENDS "${input}"
        COMMENT "Compiling ${source} (${entry}, ${profile})"
        VERBATIM)
    set(shader_headers ${shader_headers} "${output}" PARENT_SCOPE)
endfunction()

vg_shader(glass.hlsl         VS      vs_5_0 g_GlassVS        glass_vs.h)
vg_shader(glass.hlsl         PS      ps_5_0 g_GlassPS        glass_ps.h)
vg_shader(glass.hlsl         PSBasic ps_5_0 g_GlassBasicPS   glass_basic_ps.h)
vg_shader(compare.hlsl       CS      cs_5_0 g_CompareCS      compare_cs.h)
vg_shader(backdrop_edge.hlsl PS      ps_5_0 g_BackdropEdgePS backdrop_edge_ps.h)
vg_shader(backdrop_hdr.hlsl  PS      ps_5_0 g_BackdropHdrPS  backdrop_hdr_ps.h)
add_custom_target(vg_shaders DEPENDS ${shader_headers})

add_library(vitra_glass STATIC
    "${atrium_core}/render/gpu.cpp"
    "${atrium_core}/render/glass_renderer.cpp"
    log.cpp)
add_dependencies(vitra_glass vg_shaders)
target_include_directories(vitra_glass PUBLIC "${atrium_core}" PRIVATE "${generated_dir}")
target_compile_definitions(vitra_glass PUBLIC
    NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
target_link_libraries(vitra_glass PRIVATE
    d3d11 dxgi dxguid dcomp d2d1 dwrite user32 ole32 windowsapp)
