cmake_minimum_required(VERSION 3.20)
project(AgildoCompositor VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

pkg_check_modules(WLROOTS REQUIRED IMPORTED_TARGET wlroots-0.20)
pkg_check_modules(WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(PIXMAN REQUIRED IMPORTED_TARGET pixman-1)
pkg_check_modules(GDK_PIXBUF REQUIRED IMPORTED_TARGET gdk-pixbuf-2.0)
pkg_check_modules(LIBDRM REQUIRED IMPORTED_TARGET libdrm)
pkg_check_modules(LIBINPUT REQUIRED IMPORTED_TARGET libinput)
pkg_check_modules(GLESV2 REQUIRED IMPORTED_TARGET glesv2)
pkg_check_modules(EGL REQUIRED IMPORTED_TARGET egl)
pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb xcb-icccm)
pkg_check_modules(JSON_C REQUIRED IMPORTED_TARGET json-c)

set(LAYER_SHELL_XML "${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-layer-shell-unstable-v1.xml")
set(LAYER_SHELL_PROTOCOL_H "${CMAKE_CURRENT_BINARY_DIR}/wlr-layer-shell-unstable-v1-protocol.h")
set(LAYER_SHELL_CLIENT_H "${CMAKE_CURRENT_BINARY_DIR}/wlr-layer-shell-unstable-v1-client-protocol.h")
set(LAYER_SHELL_CLIENT_C "${CMAKE_CURRENT_BINARY_DIR}/wlr-layer-shell-unstable-v1-client-protocol.c")

set(FOREIGN_TOPLEVEL_XML "${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-foreign-toplevel-management-unstable-v1.xml")
set(FOREIGN_TOPLEVEL_CLIENT_H "${CMAKE_CURRENT_BINARY_DIR}/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h")
set(FOREIGN_TOPLEVEL_CLIENT_C "${CMAKE_CURRENT_BINARY_DIR}/wlr-foreign-toplevel-management-unstable-v1-client-protocol.c")

set(AGILDO_SHELL_XML "${CMAKE_CURRENT_SOURCE_DIR}/protocols/agildo-shell-v1.xml")
set(AGILDO_SHELL_SERVER_H "${CMAKE_CURRENT_BINARY_DIR}/agildo-shell-v1-protocol.h")
set(AGILDO_SHELL_CLIENT_H "${CMAKE_CURRENT_BINARY_DIR}/agildo-shell-v1-client-protocol.h")
set(AGILDO_SHELL_PROTOCOL_C "${CMAKE_CURRENT_BINARY_DIR}/agildo-shell-v1-protocol.c")

set(AGILDO_SETTINGS_XML "${CMAKE_CURRENT_SOURCE_DIR}/protocols/agildo-settings-v1.xml")
set(AGILDO_SETTINGS_SERVER_H "${CMAKE_CURRENT_BINARY_DIR}/agildo-settings-v1-protocol.h")
set(AGILDO_SETTINGS_CLIENT_H "${CMAKE_CURRENT_BINARY_DIR}/agildo-settings-v1-client-protocol.h")
set(AGILDO_SETTINGS_PROTOCOL_C "${CMAKE_CURRENT_BINARY_DIR}/agildo-settings-v1-protocol.c")

set(XDG_SHELL_XML "/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml")
set(XDG_SHELL_CLIENT_H "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h")
set(XDG_SHELL_CLIENT_C "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.c")

set(XDG_OUTPUT_XML "/usr/share/wayland-protocols/unstable/xdg-output/xdg-output-unstable-v1.xml")
set(XDG_OUTPUT_PROTOCOL_H "${CMAKE_CURRENT_BINARY_DIR}/xdg-output-unstable-v1-protocol.h")
set(XDG_OUTPUT_PROTOCOL_C "${CMAKE_CURRENT_BINARY_DIR}/xdg-output-unstable-v1-protocol.c")

add_custom_command(
    OUTPUT "${LAYER_SHELL_PROTOCOL_H}"
    COMMAND "${WAYLAND_SCANNER}" server-header "${LAYER_SHELL_XML}" "${LAYER_SHELL_PROTOCOL_H}"
    DEPENDS "${LAYER_SHELL_XML}"
    COMMENT "Gerando wlr-layer-shell-unstable-v1-protocol.h"
)

add_custom_command(
    OUTPUT "${LAYER_SHELL_CLIENT_H}"
    COMMAND "${WAYLAND_SCANNER}" client-header "${LAYER_SHELL_XML}" "${LAYER_SHELL_CLIENT_H}"
    DEPENDS "${LAYER_SHELL_XML}"
    COMMENT "Gerando wlr-layer-shell-unstable-v1-client-protocol.h"
)

add_custom_command(
    OUTPUT "${LAYER_SHELL_CLIENT_C}"
    COMMAND "${WAYLAND_SCANNER}" private-code "${LAYER_SHELL_XML}" "${LAYER_SHELL_CLIENT_C}"
    DEPENDS "${LAYER_SHELL_XML}"
    COMMENT "Gerando wlr-layer-shell-unstable-v1-client-protocol.c"
)

add_custom_command(
    OUTPUT "${FOREIGN_TOPLEVEL_CLIENT_H}"
    COMMAND "${WAYLAND_SCANNER}" client-header "${FOREIGN_TOPLEVEL_XML}" "${FOREIGN_TOPLEVEL_CLIENT_H}"
    DEPENDS "${FOREIGN_TOPLEVEL_XML}"
    COMMENT "Gerando wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
)

add_custom_command(
    OUTPUT "${FOREIGN_TOPLEVEL_CLIENT_C}"
    COMMAND "${WAYLAND_SCANNER}" private-code "${FOREIGN_TOPLEVEL_XML}" "${FOREIGN_TOPLEVEL_CLIENT_C}"
    DEPENDS "${FOREIGN_TOPLEVEL_XML}"
    COMMENT "Gerando wlr-foreign-toplevel-management-unstable-v1-client-protocol.c"
)

add_custom_command(
    OUTPUT "${AGILDO_SHELL_SERVER_H}"
    COMMAND "${WAYLAND_SCANNER}" server-header "${AGILDO_SHELL_XML}" "${AGILDO_SHELL_SERVER_H}"
    DEPENDS "${AGILDO_SHELL_XML}"
    COMMENT "Gerando agildo-shell-v1-protocol.h"
)

add_custom_command(
    OUTPUT "${AGILDO_SHELL_CLIENT_H}"
    COMMAND "${WAYLAND_SCANNER}" client-header "${AGILDO_SHELL_XML}" "${AGILDO_SHELL_CLIENT_H}"
    DEPENDS "${AGILDO_SHELL_XML}"
    COMMENT "Gerando agildo-shell-v1-client-protocol.h"
)

add_custom_command(
    OUTPUT "${AGILDO_SHELL_PROTOCOL_C}"
    COMMAND "${WAYLAND_SCANNER}" private-code "${AGILDO_SHELL_XML}" "${AGILDO_SHELL_PROTOCOL_C}"
    DEPENDS "${AGILDO_SHELL_XML}"
    COMMENT "Gerando agildo-shell-v1-protocol.c"
)

add_custom_command(
    OUTPUT "${AGILDO_SETTINGS_SERVER_H}"
    COMMAND "${WAYLAND_SCANNER}" server-header "${AGILDO_SETTINGS_XML}" "${AGILDO_SETTINGS_SERVER_H}"
    DEPENDS "${AGILDO_SETTINGS_XML}"
    COMMENT "Gerando agildo-settings-v1-protocol.h"
)

add_custom_command(
    OUTPUT "${AGILDO_SETTINGS_CLIENT_H}"
    COMMAND "${WAYLAND_SCANNER}" client-header "${AGILDO_SETTINGS_XML}" "${AGILDO_SETTINGS_CLIENT_H}"
    DEPENDS "${AGILDO_SETTINGS_XML}"
    COMMENT "Gerando agildo-settings-v1-client-protocol.h"
)

add_custom_command(
    OUTPUT "${AGILDO_SETTINGS_PROTOCOL_C}"
    COMMAND "${WAYLAND_SCANNER}" private-code "${AGILDO_SETTINGS_XML}" "${AGILDO_SETTINGS_PROTOCOL_C}"
    DEPENDS "${AGILDO_SETTINGS_XML}"
    COMMENT "Gerando agildo-settings-v1-protocol.c"
)

add_custom_command(
    OUTPUT "${XDG_SHELL_CLIENT_H}"
    COMMAND "${WAYLAND_SCANNER}" client-header "${XDG_SHELL_XML}" "${XDG_SHELL_CLIENT_H}"
    DEPENDS "${XDG_SHELL_XML}"
    COMMENT "Gerando xdg-shell-client-protocol.h"
)

add_custom_command(
    OUTPUT "${XDG_SHELL_CLIENT_C}"
    COMMAND "${WAYLAND_SCANNER}" private-code "${XDG_SHELL_XML}" "${XDG_SHELL_CLIENT_C}"
    DEPENDS "${XDG_SHELL_XML}"
    COMMENT "Gerando xdg-shell-client-protocol.c"
)

add_custom_command(
    OUTPUT "${XDG_OUTPUT_PROTOCOL_H}"
    COMMAND "${WAYLAND_SCANNER}" server-header "${XDG_OUTPUT_XML}" "${XDG_OUTPUT_PROTOCOL_H}"
    DEPENDS "${XDG_OUTPUT_XML}"
    COMMENT "Gerando xdg-output-unstable-v1-protocol.h"
)

add_custom_command(
    OUTPUT "${XDG_OUTPUT_PROTOCOL_C}"
    COMMAND "${WAYLAND_SCANNER}" private-code "${XDG_OUTPUT_XML}" "${XDG_OUTPUT_PROTOCOL_C}"
    DEPENDS "${XDG_OUTPUT_XML}"
    COMMENT "Gerando xdg-output-unstable-v1-protocol.c"
)

add_library(agildo_wlr_bridge STATIC
    src/bridge/config.c
    src/bridge/workspace.c
    src/bridge/animations.c
    src/bridge/input.c
    src/bridge/output.c
    src/bridge/layer_shell.c
    src/bridge/reveal.c
    src/bridge/blur.c
    src/bridge/toplevel.c
    src/bridge/xwayland.c
    src/bridge/protocols.c
    src/bridge/backend.c
    src/blur_gles2.c
    "${LAYER_SHELL_PROTOCOL_H}"
    "${AGILDO_SHELL_SERVER_H}"
    "${AGILDO_SHELL_PROTOCOL_C}"
    "${AGILDO_SETTINGS_SERVER_H}"
    "${AGILDO_SETTINGS_PROTOCOL_C}"
    "${XDG_OUTPUT_PROTOCOL_H}"
    "${XDG_OUTPUT_PROTOCOL_C}"
)

target_include_directories(agildo_wlr_bridge
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/bridge
        ${CMAKE_CURRENT_BINARY_DIR}
)

target_compile_definitions(agildo_wlr_bridge
    PRIVATE
        WLR_USE_UNSTABLE
        _POSIX_C_SOURCE=200809L
        _GNU_SOURCE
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
        PkgConfig::GDK_PIXBUF
        PkgConfig::LIBDRM
        PkgConfig::LIBINPUT
        PkgConfig::GLESV2
        PkgConfig::EGL
        PkgConfig::XCB
        PkgConfig::JSON_C
        m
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

add_executable(agildo-foreign-test
    tests/foreign_toplevel_test.c
    "${FOREIGN_TOPLEVEL_CLIENT_H}"
    "${FOREIGN_TOPLEVEL_CLIENT_C}"
    "${AGILDO_SHELL_CLIENT_H}"
    "${AGILDO_SHELL_PROTOCOL_C}"
)

target_include_directories(agildo-foreign-test
    PRIVATE
        ${CMAKE_CURRENT_BINARY_DIR}
)

target_compile_options(agildo-foreign-test
    PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
)

target_link_libraries(agildo-foreign-test
    PRIVATE
        PkgConfig::WAYLAND_CLIENT
)

add_executable(agildo-popup-test
    tests/xdg_popup_test.c
    "${XDG_SHELL_CLIENT_H}"
    "${XDG_SHELL_CLIENT_C}"
)

target_include_directories(agildo-popup-test
    PRIVATE
        ${CMAKE_CURRENT_BINARY_DIR}
)

target_compile_options(agildo-popup-test
    PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
)

target_link_libraries(agildo-popup-test
    PRIVATE
        PkgConfig::WAYLAND_CLIENT
)

add_executable(agildo-blur-topbar-test
    tests/blur_topbar_test.c
    "${XDG_SHELL_CLIENT_H}"
    "${XDG_SHELL_CLIENT_C}"
    "${LAYER_SHELL_CLIENT_H}"
    "${LAYER_SHELL_CLIENT_C}"
    "${AGILDO_SHELL_CLIENT_H}"
    "${AGILDO_SHELL_PROTOCOL_C}"
)

target_include_directories(agildo-blur-topbar-test
    PRIVATE
        ${CMAKE_CURRENT_BINARY_DIR}
)

target_compile_options(agildo-blur-topbar-test
    PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
)

target_link_libraries(agildo-blur-topbar-test
    PRIVATE
        PkgConfig::WAYLAND_CLIENT
)

add_executable(agildo-xwayland-steam-test
    tests/xwayland_steam_test.c
    "${FOREIGN_TOPLEVEL_CLIENT_H}"
    "${FOREIGN_TOPLEVEL_CLIENT_C}"
    "${AGILDO_SHELL_CLIENT_H}"
    "${AGILDO_SHELL_PROTOCOL_C}"
)

target_include_directories(agildo-xwayland-steam-test
    PRIVATE
        ${CMAKE_CURRENT_BINARY_DIR}
)

target_compile_options(agildo-xwayland-steam-test
    PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
)

target_link_libraries(agildo-xwayland-steam-test
    PRIVATE
        PkgConfig::WAYLAND_CLIENT
        PkgConfig::XCB
)

add_executable(agildo-xwayland-scale-test
    tests/xwayland_scale_test.c
    "${FOREIGN_TOPLEVEL_CLIENT_H}"
    "${FOREIGN_TOPLEVEL_CLIENT_C}"
    "${AGILDO_SHELL_CLIENT_H}"
    "${AGILDO_SHELL_PROTOCOL_C}"
)

target_include_directories(agildo-xwayland-scale-test
    PRIVATE
        ${CMAKE_CURRENT_BINARY_DIR}
)

target_compile_options(agildo-xwayland-scale-test
    PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
)

target_link_libraries(agildo-xwayland-scale-test
    PRIVATE
        PkgConfig::WAYLAND_CLIENT
        PkgConfig::XCB
)

add_executable(agildo-settings-protocol-test
    tests/settings_protocol_test.c
    "${AGILDO_SETTINGS_CLIENT_H}"
    "${AGILDO_SETTINGS_PROTOCOL_C}"
)

target_include_directories(agildo-settings-protocol-test
    PRIVATE
        ${CMAKE_CURRENT_BINARY_DIR}
)

target_compile_options(agildo-settings-protocol-test
    PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
)

target_link_libraries(agildo-settings-protocol-test
    PRIVATE
        PkgConfig::WAYLAND_CLIENT
)

include(GNUInstallDirs)
include(CTest)

install(TARGETS agildo-compositor
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(PROGRAMS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/start-agildo-tty.sh"
    DESTINATION "${CMAKE_INSTALL_BINDIR}"
    RENAME agildo-session
)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/agildo.desktop"
    DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/wayland-sessions"
)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/agildo-dock.service"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/systemd/user"
)

option(AGILDO_BUILD_SETTINGS "Build native agildo-settings Qt6/QML application" ON)

if(AGILDO_BUILD_SETTINGS)
    add_subdirectory(settings)
endif()
