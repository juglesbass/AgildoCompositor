import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

ScrollView {
    id: root
    contentWidth: availableWidth
    clip: true

    function findIndexById(listModel, targetId) {
        if (!listModel || !targetId) {
            return -1
        }
        const needle = String(targetId).toLowerCase()
        for (let i = 0; i < listModel.length; ++i) {
            const entry = listModel[i]
            const val = typeof entry === "object" && entry !== null ? String(entry.id || "") : String(entry)
            if (val.toLowerCase() === needle) {
                return i
            }
        }
        return -1
    }

    function findStringIndex(listModel, target) {
        if (!listModel || !target) {
            return -1
        }
        const needle = String(target).toLowerCase()
        for (let i = 0; i < listModel.length; ++i) {
            if (String(listModel[i]).toLowerCase() === needle) {
                return i
            }
        }
        return -1
    }

    FileDialog {
        id: wallpaperDialog
        title: qsTr("Escolher imagem de papel de parede")
        nameFilters: [qsTr("Imagens (*.png *.jpg *.jpeg *.webp *.bmp)")]
        onAccepted: {
            const localPath = systemAppearance.localPathFromUrl(selectedFile)
            if (localPath.length > 0) {
                compositorSettings.setWallpaper(localPath)
            }
        }
    }

    ColumnLayout {
        width: root.availableWidth
        spacing: Theme.spaceLg

        SectionHeader {
            title: qsTr("Tema e Estilo")
            subtitle: qsTr("Sincroniza modo claro/escuro, esquema Qt/KDE, tema GTK 3/4, portal xdg-desktop-portal, ícones e fonte.")
        }

        SettingsCard {
            SegmentedRow {
                title: qsTr("Modo de aparência")
                description: qsTr("Define a preferência claro/escuro do aplicativo e do portal do sistema")
                options: [qsTr("Sistema"), qsTr("Escuro"), qsTr("Claro")]
                currentIndex: systemInfo.themeMode
                onSelected: function(idx) {
                    systemInfo.themeMode = idx
                    if (idx === 1) {
                        systemAppearance.setDarkMode(true)
                    } else if (idx === 2) {
                        systemAppearance.setDarkMode(false)
                    }
                }
            }

            ComboRow {
                title: qsTr("Esquema de cores Qt / KDE")
                description: systemAppearance.activeColorScheme.length > 0
                             ? qsTr("Ativo: %1").arg(systemAppearance.activeColorScheme)
                             : qsTr("Padrão da sessão")
                model: systemAppearance.colorSchemes
                textRole: "name"
                currentIndex: Math.max(0, root.findIndexById(systemAppearance.colorSchemes, systemAppearance.activeColorScheme))
                onActivated: function(idx) {
                    if (idx >= 0 && idx < systemAppearance.colorSchemes.length) {
                        systemAppearance.applyColorScheme(systemAppearance.colorSchemes[idx].id)
                    }
                }
            }

            ComboRow {
                title: qsTr("Tema GTK 3 / GTK 4")
                description: systemAppearance.activeGtkTheme.length > 0
                             ? qsTr("Ativo: %1").arg(systemAppearance.activeGtkTheme)
                             : qsTr("Configurado via GSettings e settings.ini")
                model: systemAppearance.gtkThemes
                textRole: "name"
                currentIndex: Math.max(0, root.findIndexById(systemAppearance.gtkThemes, systemAppearance.activeGtkTheme))
                onActivated: function(idx) {
                    if (idx >= 0 && idx < systemAppearance.gtkThemes.length) {
                        systemAppearance.setGtkTheme(systemAppearance.gtkThemes[idx].id)
                    }
                }
            }

            ComboRow {
                title: qsTr("Tema de ícones")
                description: systemAppearance.activeIconTheme.length > 0
                             ? qsTr("Ativo: %1").arg(systemAppearance.activeIconTheme)
                             : qsTr("Aplicado em Qt, GTK e GSettings")
                model: systemAppearance.iconThemes
                textRole: "name"
                currentIndex: Math.max(0, root.findIndexById(systemAppearance.iconThemes, systemAppearance.activeIconTheme))
                onActivated: function(idx) {
                    if (idx >= 0 && idx < systemAppearance.iconThemes.length) {
                        systemAppearance.setIconTheme(systemAppearance.iconThemes[idx].id)
                    }
                }
            }

            ComboRow {
                title: qsTr("Fonte padrão da interface")
                description: qsTr("Família tipográfica aplicada aos aplicativos Qt e GTK")
                model: systemAppearance.fontFamilies
                currentIndex: Math.max(0, root.findStringIndex(systemAppearance.fontFamilies, systemAppearance.activeFontFamily))
                onActivated: function(idx) {
                    if (idx >= 0 && idx < systemAppearance.fontFamilies.length) {
                        systemAppearance.setSystemFont(systemAppearance.fontFamilies[idx], systemAppearance.activeFontSize)
                    }
                }
            }

            SliderRow {
                title: qsTr("Tamanho da fonte")
                description: qsTr("Tamanho em pontos (7 a 20 pt)")
                showDivider: false
                from: 7
                to: 20
                stepSize: 1
                suffix: " pt"
                value: systemAppearance.activeFontSize
                onMoved: function(val) {
                    systemAppearance.setSystemFont(systemAppearance.activeFontFamily, Math.round(val))
                }
            }
        }

        SectionHeader {
            title: qsTr("Ponteiro do Mouse (Cursor)")
            subtitle: qsTr("Aplicado ao vivo pelo AgildoCompositor e sincronizado para clientes GTK e Qt.")
        }

        SettingsCard {
            ComboRow {
                title: qsTr("Tema do cursor")
                description: compositorSettings.cursorTheme.length > 0
                             ? qsTr("Ativo no compositor: %1").arg(compositorSettings.cursorTheme)
                             : qsTr("Tema padrão XCursor")
                model: systemAppearance.cursorThemes
                textRole: "name"
                controlEnabled: compositorSettings.connected
                currentIndex: Math.max(0, root.findIndexById(systemAppearance.cursorThemes, compositorSettings.cursorTheme))
                onActivated: function(idx) {
                    if (idx >= 0 && idx < systemAppearance.cursorThemes.length) {
                        const nextTheme = systemAppearance.cursorThemes[idx].id
                        compositorSettings.setCursorConfig(nextTheme, compositorSettings.cursorSize)
                        systemAppearance.syncCursorToToolkits(nextTheme, compositorSettings.cursorSize)
                    }
                }
            }

            SliderRow {
                title: qsTr("Tamanho do cursor")
                description: qsTr("16 px a 64 px em tempo real")
                showDivider: false
                from: 16
                to: 64
                stepSize: 2
                suffix: " px"
                controlEnabled: compositorSettings.connected
                value: compositorSettings.cursorSize
                onMoved: function(val) {
                    const px = Math.round(val)
                    compositorSettings.setCursorConfig(compositorSettings.cursorTheme, px)
                    systemAppearance.syncCursorToToolkits(compositorSettings.cursorTheme, px)
                }
            }
        }

        SectionHeader {
            title: qsTr("Papel de Parede")
            subtitle: qsTr("Troca em tempo real com atualização imediata do blur da barra e da dock.")
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Imagem atual")
                description: compositorSettings.wallpaperPath.length > 0
                             ? compositorSettings.wallpaperPath
                             : qsTr("Nenhum papel de parede definido")
                showDivider: systemAppearance.wallpapers.length > 0

                Button {
                    id: pickWallBtn
                    text: qsTr("Escolher arquivo…")
                    enabled: compositorSettings.connected
                    onClicked: wallpaperDialog.open()
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: pickWallBtn.hovered ? Theme.controlHoverBg : Theme.controlBg
                        border.width: 1
                        border.color: Theme.controlBorder
                        opacity: pickWallBtn.enabled ? 1.0 : 0.45
                    }
                    contentItem: Text {
                        text: pickWallBtn.text
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontHint
                        leftPadding: 10
                        rightPadding: 10
                        topPadding: 5
                        bottomPadding: 5
                    }
                }

                Button {
                    id: reloadWallBtn
                    text: qsTr("Atualizar")
                    onClicked: systemAppearance.refreshWallpapers()
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: reloadWallBtn.hovered ? Theme.controlHoverBg : Theme.controlBg
                        border.width: 1
                        border.color: Theme.controlBorder
                    }
                    contentItem: Text {
                        text: reloadWallBtn.text
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontHint
                        leftPadding: 10
                        rightPadding: 10
                        topPadding: 5
                        bottomPadding: 5
                    }
                }
            }

            GridLayout {
                visible: systemAppearance.wallpapers.length > 0
                Layout.fillWidth: true
                columns: Math.max(2, Math.floor((root.availableWidth - 40) / 172))
                columnSpacing: Theme.spaceMd
                rowSpacing: Theme.spaceMd

                Repeater {
                    model: systemAppearance.wallpapers

                    delegate: Rectangle {
                        id: wallTile
                        required property var modelData
                        readonly property bool isCurrent: compositorSettings.wallpaperPath === modelData.path

                        Layout.fillWidth: true
                        Layout.preferredHeight: 108
                        radius: Theme.radiusMd
                        color: Theme.controlBg
                        border.width: isCurrent ? 2 : 1
                        border.color: isCurrent ? Theme.accent : Theme.cardBorder
                        clip: true

                        Image {
                            anchors.fill: parent
                            anchors.margins: 2
                            source: wallTile.modelData.fileUrl
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            cache: true
                            sourceSize.width: 280
                            sourceSize.height: 180
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 24
                            color: Qt.rgba(0, 0, 0, 0.58)

                            Text {
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                text: wallTile.modelData.name
                                color: "#FFFFFF"
                                font.pixelSize: 11
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            enabled: compositorSettings.connected
                            cursorShape: Qt.PointingHandCursor
                            onClicked: compositorSettings.setWallpaper(wallTile.modelData.path)
                        }
                    }
                }
            }
        }
    }
}
