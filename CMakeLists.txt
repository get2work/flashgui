cmake_minimum_required(VERSION 3.21)
project(flashgui VERSION 1.0.0 LANGUAGES C CXX)

if(NOT WIN32)
    message(FATAL_ERROR "flashgui is Win32 only (Direct3D 11 and 12)")
endif()

option(FLASHGUI_BUILD_EXAMPLES "Build exe_demo, hosted_demo and ui_demo" OFF)
option(FLASHGUI_STATIC_RUNTIME "Use the static crt (/MT, /MTd) when CMAKE_MSVC_RUNTIME_LIBRARY is not set" OFF)
option(FLASHGUI_INSTALL_FLAT_ARCHIVES "Install all archives directly in lib (requires separate prefixes per configuration)" OFF)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# the crt follows CMAKE_MSVC_RUNTIME_LIBRARY (vcpkg port builds set it from the triplet), cmake's default is /MD, /MDd.
# whatever links flashgui has to use the same one
if(FLASHGUI_STATIC_RUNTIME AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# d3dx12.h, only the library's own sources include it
find_package(directx-headers CONFIG REQUIRED)

add_library(flashgui STATIC
    flashgui/curves.cpp
    flashgui/draw_batch.cpp
    flashgui/dx11_backend.cpp
    flashgui/dx11_hosted_backend.cpp
    flashgui/dx11_pipeline.cpp
    flashgui/dx12_backend.cpp
    flashgui/dx12_custody.cpp
    flashgui/dx12_hosted_backend.cpp
    flashgui/dx12_pipeline.cpp
    flashgui/effects.cpp
    flashgui/flashgui.cpp
    flashgui/fonts.cpp
    flashgui/frame_pacer.cpp
    flashgui/hosted.cpp
    flashgui/image_decoder.cpp
    flashgui/input.cpp
    flashgui/pch.cpp
    flashgui/preview.cpp
    flashgui/renderer.cpp
    flashgui/text_layout.cpp
    flashgui/win32_input.cpp
    flashgui/ui.cpp
    flashgui/ui_basic.cpp
    flashgui/ui_edit.cpp
    flashgui/ui_choice.cpp
    flashgui/ui_color.cpp
    flashgui/ui_keybind.cpp
    flashgui/ui_layout.cpp
    flashgui/ui_nav.cpp
    flashgui/ui_notice.cpp
    flashgui/ui_paint.cpp
    flashgui/ui_plot.cpp
    flashgui/ui_popup.cpp
    flashgui/ui_route.cpp
    flashgui/ui_slider.cpp
    flashgui/ui_style.cpp
    flashgui/ui_text.cpp
    flashgui/ui_text_field.cpp
    flashgui/ui_values.cpp
    flashgui/ui_window.cpp
    flashgui/window.cpp
    flashgui/window_control.cpp
    flashgui/window_frame.cpp
    flashgui/shaders/quad_ps.c
    flashgui/shaders/quad_vs.c
)
add_library(flashgui::flashgui ALIAS flashgui)

target_include_directories(flashgui
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/flashgui/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/flashgui
)

# the library is built as c++latest / clatest like the vcxproj, the public headers only need c++17
set_target_properties(flashgui PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    C_STANDARD 23
    C_STANDARD_REQUIRED ON
)
target_compile_features(flashgui INTERFACE cxx_std_17)

target_compile_definitions(flashgui PRIVATE
    NOMINMAX
    UNICODE
    _UNICODE
    _LIB
)

target_compile_options(flashgui PRIVATE /W3 /sdl /permissive- /utf-8)

target_precompile_headers(flashgui PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/flashgui/pch.h>)

target_link_libraries(flashgui
    PRIVATE
        $<BUILD_INTERFACE:Microsoft::DirectX-Headers>
    PUBLIC
        d3d11
        d3d12
        dxgi
        dcomp # per_pixel_alpha binds the swapchain to the window through directcomposition
        d3dcompiler
        dwrite
        dxguid # IID_ID3D12Device from d3dx12's UpdateSubresources, the .sln gets it from vcpkg's DirectX-Guids auto-link
)

if(FLASHGUI_BUILD_EXAMPLES)
    add_executable(exe_demo WIN32
        exe_demo/pch.cpp
        exe_demo/winmain.cpp
    )
    set_target_properties(exe_demo PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
    target_compile_definitions(exe_demo PRIVATE NOMINMAX UNICODE _UNICODE)
    target_compile_options(exe_demo PRIVATE /W3 /sdl /permissive- /utf-8)
    target_precompile_headers(exe_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/exe_demo/pch.h)
    target_link_libraries(exe_demo PRIVATE flashgui)

    add_executable(hosted_demo
        hosted_demo/pch.cpp
        hosted_demo/user_swapchain.cpp
        hosted_demo/winmain.cpp
    )
    set_target_properties(hosted_demo PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
    target_compile_definitions(hosted_demo PRIVATE NOMINMAX UNICODE _UNICODE)
    target_compile_options(hosted_demo PRIVATE /W3 /sdl /permissive- /utf-8)
    target_precompile_headers(hosted_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/hosted_demo/pch.h)
    target_link_libraries(hosted_demo PRIVATE flashgui)

    # like ui_demo.vcxproj: what the public headers ask of a program, c++17 and no pch
    add_executable(ui_demo WIN32
        ui_demo/gallery.cpp
        ui_demo/page_basics.cpp
        ui_demo/page_choices.cpp
        ui_demo/page_color.cpp
        ui_demo/page_example.cpp
        ui_demo/page_graphics.cpp
        ui_demo/page_layout.cpp
        ui_demo/page_notices.cpp
        ui_demo/page_popups.cpp
        ui_demo/page_settings.cpp
        ui_demo/page_text.cpp
        ui_demo/page_values.cpp
        ui_demo/winmain.cpp
    )
    set_target_properties(ui_demo PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_definitions(ui_demo PRIVATE NOMINMAX UNICODE _UNICODE)
    target_compile_options(ui_demo PRIVATE /W4 /sdl /permissive- /utf-8)
    target_link_libraries(ui_demo PRIVATE flashgui)
endif()

# keep the release path; vcpkg port builds already install debug under a separate prefix
set(flashgui_archive_dir "${CMAKE_INSTALL_LIBDIR}")
if(NOT FLASHGUI_INSTALL_FLAT_ARCHIVES)
    string(APPEND flashgui_archive_dir "$<$<NOT:$<CONFIG:Release>>:/$<CONFIG>>")
endif()

install(TARGETS flashgui
    EXPORT flashgui-targets
    ARCHIVE DESTINATION "${flashgui_archive_dir}"
)

install(DIRECTORY flashgui/include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(EXPORT flashgui-targets
    FILE flashgui-targets.cmake
    NAMESPACE flashgui::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/flashgui
)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/flashgui-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/flashgui-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/flashgui
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/flashgui-config-version.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/flashgui-config.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/flashgui-config-version.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/flashgui
)
