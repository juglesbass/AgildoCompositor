set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS
    Core
    Gui
    Qml
    Quick
    QuickControls2
    WaylandClient
    Network
    DBus
    LinguistTools
)

if(COMMAND qt_policy)
    qt_policy(SET QTP0001 NEW)
    qt_policy(SET QTP0006 NEW)
endif()

set(AGILDO_SETTINGS_SOURCES
    src/main.cpp
    src/single_instance.h
    src/single_instance.cpp
    src/compositor_settings_client.h
    src/compositor_settings_client.cpp
    src/output_manager_client.h
    src/output_manager_client.cpp
    src/system_appearance_controller.h
    src/system_appearance_controller.cpp
    src/system_info_helper.h
    src/system_info_helper.cpp
)

add_executable(agildo-settings
    ${AGILDO_SETTINGS_SOURCES}
)

# Reutiliza diretamente os protocolos unicos do compositor, sem duplicar XML.
qt6_generate_wayland_protocol_client_sources(agildo-settings
    FILES
        "${CMAKE_SOURCE_DIR}/protocols/agildo-settings-v1.xml"
        "${CMAKE_SOURCE_DIR}/protocols/wlr-output-management-unstable-v1.xml"
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set_source_files_properties(
        "${CMAKE_CURRENT_BINARY_DIR}/qwayland-agildo-settings-v1.cpp"
        "${CMAKE_CURRENT_BINARY_DIR}/wayland-agildo-settings-v1-protocol.c"
        "${CMAKE_CURRENT_BINARY_DIR}/qwayland-wlr-output-management-unstable-v1.cpp"
        "${CMAKE_CURRENT_BINARY_DIR}/wayland-wlr-output-management-unstable-v1-protocol.c"
        PROPERTIES COMPILE_OPTIONS "-Wno-shadow;-Wno-unused-parameter"
    )
endif()

target_include_directories(agildo-settings
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_BINARY_DIR}"
)

target_compile_definitions(agildo-settings
    PRIVATE
        AGILDO_SETTINGS_VERSION="${PROJECT_VERSION}"
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(agildo-settings
        PRIVATE
            -Wall
            -Wextra
    )
endif()

target_link_libraries(agildo-settings
    PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::WaylandClient
        Qt6::Network
        Qt6::DBus
        PkgConfig::WAYLAND_CLIENT
)

set(AGILDO_SETTINGS_QML_FILES
    qml/Main.qml
    qml/Theme.qml
    qml/components/SectionHeader.qml
    qml/components/SettingsCard.qml
    qml/components/SettingsRow.qml
    qml/components/ToggleRow.qml
    qml/components/SliderRow.qml
    qml/components/ComboRow.qml
    qml/components/SegmentedRow.qml
    qml/components/ConfirmCountdownDialog.qml
    qml/pages/AppearancePage.qml
    qml/pages/DisplaysPage.qml
    qml/pages/InputPage.qml
    qml/pages/EffectsPage.qml
    qml/pages/SystemToolsPage.qml
    qml/pages/AboutPage.qml
)

foreach(_qml_file IN LISTS AGILDO_SETTINGS_QML_FILES)
    get_filename_component(_qml_alias "${_qml_file}" NAME)
    set_source_files_properties("${_qml_file}" PROPERTIES QT_RESOURCE_ALIAS "${_qml_alias}")
endforeach()
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt6_add_qml_module(agildo-settings
    URI AgildoSettings
    VERSION 1.0
    QML_FILES ${AGILDO_SETTINGS_QML_FILES}
)

set(_agildo_settings_icon_svg "${CMAKE_CURRENT_SOURCE_DIR}/data/agildo-settings.svg")
set_source_files_properties("${_agildo_settings_icon_svg}" PROPERTIES QT_RESOURCE_ALIAS "agildo-settings.svg")
qt_add_resources(agildo-settings "agildo_settings_icons"
    PREFIX "/icons"
    FILES "${_agildo_settings_icon_svg}"
)

qt_add_translations(agildo-settings
    TS_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/agildo-settings_pt_BR.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/agildo-settings_en_US.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/agildo-settings_pt_PT.ts"
    SOURCES ${AGILDO_SETTINGS_QML_FILES} ${AGILDO_SETTINGS_SOURCES}
    RESOURCE_PREFIX "/i18n"
    LUPDATE_OPTIONS -locations relative -no-obsolete
)

include(GNUInstallDirs)
install(TARGETS agildo-settings
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/data/agildo-settings.desktop"
    DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications"
)
install(FILES "${_agildo_settings_icon_svg}"
    DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/scalable/apps"
)
