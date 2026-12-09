import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: root

    visible: true
    width: 880
    height: 620
    minimumWidth: 720
    minimumHeight: 520
    color: Theme.windowBg
    title: qsTr("Configurações do Sistema")

    property string activePageId: "appearance"
    property string searchQuery: ""

    readonly property var allPages: [
        {
            id: "appearance",
            title: qsTr("Aparência"),
            source: "AppearancePage.qml",
            badgeColor: "#0A84FF",
            glyph: "◑",
            keywords: "aparencia appearance tema theme wallpaper fundo cursor ponteiro pointer icone icon"
        },
        {
            id: "displays",
            title: qsTr("Telas e XWayland"),
            source: "DisplaysPage.qml",
            badgeColor: "#30D158",
            glyph: "▭",
            keywords: "telas displays monitor resolucao resolution escala scale xwayland steam jogos x11"
        },
        {
            id: "input",
            title: qsTr("Mouse e Teclado"),
            source: "InputPage.qml",
            badgeColor: "#FF9F0A",
            glyph: "⌨",
            keywords: "mouse touchpad ponteiro pointer teclado keyboard layout xkb repeticao repeat scroll"
        },
        {
            id: "effects",
            title: qsTr("Efeitos"),
            source: "EffectsPage.qml",
            badgeColor: "#BF5AF2",
            glyph: "✦",
            keywords: "efeitos effects minimizar minimize lampada lamp achatar squash animacao animation"
        },
        {
            id: "system",
            title: qsTr("Som, Rede e Bluetooth"),
            source: "SystemToolsPage.qml",
            badgeColor: "#FF453A",
            glyph: "◎",
            keywords: "som sound audio volume rede network wifi bluetooth pavucontrol blueman"
        },
        {
            id: "about",
            title: qsTr("Sobre"),
            source: "AboutPage.qml",
            badgeColor: "#64D2FF",
            glyph: "ⓘ",
            keywords: "sobre about versao version compositor gpu driver sistema system"
        }
    ]

    readonly property var filteredPages: {
        const q = searchQuery.trim().toLowerCase()
        if (q.length === 0) {
            return allPages
        }
        return allPages.filter(function(item) {
            return item.id.indexOf(q) >= 0 ||
                   item.title.toLowerCase().indexOf(q) >= 0 ||
                   item.keywords.indexOf(q) >= 0
        })
    }

    function findPageById(pageId) {
        const needle = (pageId || "").trim().toLowerCase()
        for (let i = 0; i < allPages.length; ++i) {
            if (allPages[i].id === needle) {
                return allPages[i]
            }
        }
        return allPages[0]
    }

    function navigateToPage(pageId) {
        const target = findPageById(pageId)
        activePageId = target.id
        for (let i = 0; i < filteredPages.length; ++i) {
            if (filteredPages[i].id === target.id) {
                sidebarList.currentIndex = i
                break
            }
        }
        if (pageStack.currentItem && pageStack.currentItem.objectName === target.id) {
            return
        }
        pageStack.replace(null, Qt.resolvedUrl(target.source), { objectName: target.id })
    }

    Component.onCompleted: {
        navigateToPage(typeof initialPage === "string" && initialPage.length > 0 ? initialPage : "appearance")
    }

    Binding {
        target: Theme
        property: "dark"
        value: systemInfo.themeMode === 1
               ? true
               : (systemInfo.themeMode === 2 ? false : systemAppearance.preferDark)
    }

    Binding {
        target: Theme
        property: "reduceMotion"
        value: systemInfo.reduceMotion
    }

    Shortcut {
        sequence: StandardKey.Find
        onActivated: searchField.forceActiveFocus()
    }

    Shortcut {
        sequence: StandardKey.Quit
        onActivated: root.close()
    }

    Shortcut { sequence: "Alt+1"; onActivated: root.navigateToPage("appearance") }
    Shortcut { sequence: "Alt+2"; onActivated: root.navigateToPage("displays") }
    Shortcut { sequence: "Alt+3"; onActivated: root.navigateToPage("input") }
    Shortcut { sequence: "Alt+4"; onActivated: root.navigateToPage("effects") }
    Shortcut { sequence: "Alt+5"; onActivated: root.navigateToPage("system") }
    Shortcut { sequence: "Alt+6"; onActivated: root.navigateToPage("about") }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // Barra lateral esquerda estilo macOS
        Rectangle {
            Layout.preferredWidth: 244
            Layout.fillHeight: true
            color: Theme.sidebarBg

            Rectangle {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                width: 1
                color: Theme.sidebarBorder
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spaceMd
                spacing: Theme.spaceMd

                // Campo de busca
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    radius: Theme.radiusMd
                    color: Theme.cardBg
                    border.width: 1
                    border.color: searchField.activeFocus ? Theme.accent : Theme.cardBorder

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 8
                        spacing: 6

                        Text {
                            text: "⌕"
                            color: Theme.textMuted
                            font.pixelSize: 15
                        }

                        TextField {
                            id: searchField
                            Layout.fillWidth: true
                            placeholderText: qsTr("Buscar")
                            placeholderTextColor: Theme.textMuted
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontBody
                            background: null
                            padding: 0
                            selectByMouse: true
                            onTextChanged: root.searchQuery = text
                            Keys.onEscapePressed: {
                                if (text.length > 0) {
                                    text = ""
                                } else {
                                    focus = false
                                }
                            }
                        }

                        Text {
                            visible: searchField.text.length > 0
                            text: "✕"
                            color: Theme.textMuted
                            font.pixelSize: 12
                            MouseArea {
                                anchors.fill: parent
                                anchors.margins: -4
                                cursorShape: Qt.PointingHandCursor
                                onClicked: searchField.text = ""
                            }
                        }
                    }
                }

                // Lista de categorias
                ListView {
                    id: sidebarList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 4
                    focus: true
                    activeFocusOnTab: true
                    keyNavigationEnabled: true
                    model: root.filteredPages

                    onCurrentIndexChanged: {
                        if (activeFocus && currentIndex >= 0 && currentIndex < root.filteredPages.length) {
                            root.navigateToPage(root.filteredPages[currentIndex].id)
                        }
                    }

                    Keys.onReturnPressed: {
                        if (currentIndex >= 0 && currentIndex < root.filteredPages.length) {
                            root.navigateToPage(root.filteredPages[currentIndex].id)
                        }
                    }
                    Keys.onSpacePressed: {
                        if (currentIndex >= 0 && currentIndex < root.filteredPages.length) {
                            root.navigateToPage(root.filteredPages[currentIndex].id)
                        }
                    }

                    delegate: Rectangle {
                        id: navItem
                        required property int index
                        required property var modelData
                        readonly property bool selected: root.activePageId === modelData.id

                        width: sidebarList.width
                        height: 38
                        radius: Theme.radiusMd
                        color: selected
                               ? Theme.sidebarItemSelected
                               : (navMouse.containsMouse ? Theme.sidebarItemHover : "transparent")
                        border.width: (sidebarList.activeFocus && sidebarList.currentIndex === index) ? 2 : 0
                        border.color: selected ? "#FFFFFF" : Theme.accent

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 10

                            Rectangle {
                                width: 24
                                height: 24
                                radius: 6
                                color: navItem.selected ? Qt.rgba(1, 1, 1, 0.22) : navItem.modelData.badgeColor

                                Text {
                                    anchors.centerIn: parent
                                    text: navItem.modelData.glyph
                                    color: "#FFFFFF"
                                    font.pixelSize: 13
                                    font.weight: Font.DemiBold
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: navItem.modelData.title
                                color: navItem.selected ? Theme.accentText : Theme.textPrimary
                                font.pixelSize: Theme.fontBody
                                font.weight: navItem.selected ? Font.DemiBold : Font.Normal
                                elide: Text.ElideRight
                            }
                        }

                        MouseArea {
                            id: navMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.navigateToPage(navItem.modelData.id)
                        }
                    }

                    Text {
                        anchors.centerIn: parent
                        width: parent.width - 16
                        visible: root.filteredPages.length === 0
                        text: qsTr("Nenhum ajuste encontrado para \"%1\"").arg(root.searchQuery)
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontHint
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }

        // Area principal de conteudo
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.contentBg

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                // Cabecalho da pagina
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 54
                    color: Theme.contentBg

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: Theme.divider
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spaceXl
                        anchors.rightMargin: Theme.spaceXl

                        Text {
                            Layout.fillWidth: true
                            text: root.findPageById(root.activePageId).title
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontPageTitle
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }

                        Rectangle {
                            radius: 10
                            height: 24
                            implicitWidth: statusRow.implicitWidth + 16
                            color: compositorSettings.connected
                                   ? Qt.rgba(34 / 255, 197 / 255, 94 / 255, 0.14)
                                   : Qt.rgba(245 / 255, 158 / 255, 11 / 255, 0.14)

                            RowLayout {
                                id: statusRow
                                anchors.centerIn: parent
                                spacing: 6

                                Rectangle {
                                    width: 7
                                    height: 7
                                    radius: 4
                                    color: compositorSettings.connected ? Theme.success : Theme.warning
                                }

                                Text {
                                    text: compositorSettings.connected
                                          ? qsTr("Compositor conectado")
                                          : qsTr("Compositor desconectado")
                                    color: compositorSettings.connected ? Theme.success : Theme.warning
                                    font.pixelSize: Theme.fontHint
                                    font.weight: Font.Medium
                                }
                            }
                        }
                    }
                }

                // Banner se desconectado do AgildoCompositor
                Rectangle {
                    visible: !compositorSettings.connected
                    Layout.fillWidth: true
                    Layout.margins: Theme.spaceXl
                    Layout.bottomMargin: 0
                    Layout.preferredHeight: 44
                    radius: Theme.radiusMd
                    color: Qt.rgba(245 / 255, 158 / 255, 11 / 255, 0.12)
                    border.width: 1
                    border.color: Qt.rgba(245 / 255, 158 / 255, 11 / 255, 0.35)

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spaceMd
                        anchors.rightMargin: Theme.spaceMd
                        spacing: Theme.spaceMd

                        Text {
                            Layout.fillWidth: true
                            text: qsTr("Interface agildo_settings_v1 indisponível nesta sessão. Inicie no AgildoCompositor para aplicar alterações ao vivo.")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontHint
                            elide: Text.ElideRight
                        }

                        Button {
                            id: reconnectBtn
                            text: qsTr("Reconectar")
                            onClicked: {
                                compositorSettings.reconnect()
                                outputManager.reconnect()
                            }
                            background: Rectangle {
                                radius: Theme.radiusSm
                                color: reconnectBtn.hovered ? Theme.controlHoverBg : Theme.controlBg
                                border.width: 1
                                border.color: Theme.controlBorder
                            }
                            contentItem: Text {
                                text: reconnectBtn.text
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontHint
                                leftPadding: 10
                                rightPadding: 10
                                topPadding: 4
                                bottomPadding: 4
                            }
                        }
                    }
                }

                // Carregamento sob demanda das paginas
                StackView {
                    id: pageStack
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.margins: Theme.spaceXl
                    clip: true

                    replaceEnter: Transition {
                        PropertyAnimation {
                            property: "opacity"
                            from: 0.0
                            to: 1.0
                            duration: Theme.animShort
                            easing.type: Easing.OutCubic
                        }
                    }
                    replaceExit: Transition {
                        PropertyAnimation {
                            property: "opacity"
                            from: 1.0
                            to: 0.0
                            duration: Theme.animFast
                            easing.type: Easing.InCubic
                        }
                    }
                }
            }
        }
    }
}
