cmake_minimum_required(VERSION 3.20)
project(TaskbarSnow LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(sim_test tests/sim_test.cpp src/snow_sim.cpp)
enable_testing()
add_test(NAME sim_test COMMAND sim_test)

if(MSVC)
    add_compile_options(/utf-8 /W4 /permissive-)
endif()

if(WIN32)
    enable_language(RC)
    # 静态链接运行库，成品只有一个 exe，无需安装任何依赖。
    set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
    add_executable(TaskbarSnow WIN32
        src/main.cpp src/desktop.cpp src/renderer.cpp src/snow_sim.cpp res/app.rc)
    target_compile_definitions(TaskbarSnow PRIVATE
        UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
        WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000003)
    target_link_libraries(TaskbarSnow PRIVATE
        comctl32 d2d1 d3d11 dcomp dwmapi dxgi shcore shell32 wtsapi32)

    add_executable(fake_wallpaper WIN32 tests/fake_wallpaper.cpp tests/fake_wallpaper.rc)
    target_compile_definitions(fake_wallpaper PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000003)
    target_link_libraries(fake_wallpaper PRIVATE d3d11 dxgi)

    if(MSVC)
        target_link_options(TaskbarSnow PRIVATE /MANIFEST:NO)
        target_link_options(fake_wallpaper PRIVATE /MANIFEST:NO)
    else()
        target_link_options(TaskbarSnow PRIVATE -municode -static -s)
        target_link_options(fake_wallpaper PRIVATE -municode -static)
        set_source_files_properties(res/app.rc PROPERTIES COMPILE_OPTIONS "-c;65001")
    endif()
endif()
