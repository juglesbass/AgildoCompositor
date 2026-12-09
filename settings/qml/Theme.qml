pragma Singleton
import QtQuick

QtObject {
    id: theme

    // Detecta esquema escuro do sistema; permite alternancia manual e reducao de movimento.
    property bool dark: Qt.styleHints.colorScheme === Qt.ColorScheme.Dark
    property bool reduceMotion: false
    readonly property int animShort: reduceMotion ? 0 : 130
    readonly property int animFast: reduceMotion ? 0 : 85

    // Superficies e fundos (tokens baseados em DockTheme / DockSettingsWindow)
    readonly property color windowBg: dark ? "#16181F" : "#F3F4F7"
    readonly property color sidebarBg: dark ? "#12141A" : "#EAECEF"
    readonly property color sidebarBorder: dark ? "#252934" : "#D4D8E0"
    readonly property color sidebarItemHover: dark ? Qt.rgba(1, 1, 1, 0.06) : Qt.rgba(0, 0, 0, 0.05)
    readonly property color sidebarItemSelected: accent
    readonly property color contentBg: dark ? "#181B23" : "#F5F6F9"

    readonly property color cardBg: dark ? "#20242E" : "#FFFFFF"
    readonly property color cardBorder: dark ? "#2C313E" : "#E1E4EB"
    readonly property color divider: dark ? "#2B303C" : "#EAECEF"

    readonly property color controlBg: dark ? "#2A2F3B" : "#F0F2F6"
    readonly property color controlHoverBg: dark ? "#343A48" : "#E5E8EE"
    readonly property color controlBorder: dark ? "#3A404F" : "#CFD5DF"

    // Texto
    readonly property color textPrimary: dark ? "#F3F4F6" : "#111827"
    readonly property color textSecondary: dark ? "#A1A7B4" : "#4B5563"
    readonly property color textMuted: dark ? "#757C8A" : "#6B7280"

    // Destaque e estados semanticos
    readonly property color accent: dark ? "#0A84FF" : "#007AFF"
    readonly property color accentSoft: dark ? Qt.rgba(10 / 255, 132 / 255, 1, 0.18) : Qt.rgba(0, 122 / 255, 1, 0.12)
    readonly property color accentText: "#FFFFFF"
    readonly property color success: "#22C55E"
    readonly property color warning: "#F59E0B"
    readonly property color danger: "#EF4444"

    // Escala de espacamento (grid 4 px)
    readonly property int spaceXs: 4
    readonly property int spaceSm: 8
    readonly property int spaceMd: 12
    readonly property int spaceLg: 16
    readonly property int spaceXl: 20

    // Raios
    readonly property int radiusSm: 6
    readonly property int radiusMd: 10
    readonly property int radiusCard: 12

    // Tipografia
    readonly property int fontPageTitle: 20
    readonly property int fontSection: 13
    readonly property int fontBody: 13
    readonly property int fontHint: 12
}
