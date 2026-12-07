cmake_minimum_required(VERSION 3.20)
project(AgildoCompositor VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(WLROOTS REQUIRED IMPORTED_TARGET wlroots-0.20)
pkg_check_modules(WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(PIXMAN REQUIRED IMPORTED_TARGET pixman-1)

add_library(agildo_wlr_bridge STATIC
    src/wlr_bridge.c
)

target_include_directories(agildo_wlr_bridge
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_definitions(agildo_wlr_bridge
    PRIVATE
        WLR_USE_UNSTABLE
        _POSIX_C_SOURCE=200809L
)

target_compile_options(agildo_wlr_bridge
    PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
)

target_link_libraries(agildo_wlr_bridge
    PRIVATE
        PkgConfig::WLROOTS
        PkgConfig::WAYLAND_SERVER
        PkgConfig::XKBCOMMON
        PkgConfig::PIXMAN
)

add_executable(agildo-compositor
    src/main.cpp
    src/compositor.cpp
)

target_compile_options(agildo-compositor
    PRIVATE
        -Wall
        -Wextra
)

target_link_libraries(agildo-compositor
    PRIVATE
        agildo_wlr_bridge
)
