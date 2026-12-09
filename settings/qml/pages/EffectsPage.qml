import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    contentWidth: availableWidth
    clip: true

    property bool previewPlaying: true
    property real animProgress: 0.0

    readonly property bool isSquash: compositorSettings.minimizeEffect === 1

    SequentialAnimation on animProgress {
        id: loopAnim
        running: root.previewPlaying && !Theme.reduceMotion
        loops: Animation.Infinite
        PauseAnimation { duration: 450 }
        NumberAnimation { from: 0.0; to: 1.0; duration: 520; easing.type: Easing.InOutCubic }
        PauseAnimation { duration: 350 }
        NumberAnimation { from: 1.0; to: 0.0; duration: 520; easing.type: Easing.InOutCubic }
        PauseAnimation { duration: 500 }
    }

    ColumnLayout {
        width: root.availableWidth
        spacing: Theme.spaceLg

        SectionHeader {
            title: qsTr("Efeitos de Minimização")
            subtitle: qsTr("Escolha a animação nativa do AgildoCompositor ao minimizar e restaurar janelas.")
        }

        SettingsCard {
            SegmentedRow {
                title: qsTr("Efeito ao minimizar")
                description: qsTr("Alteração imediata e salva em ~/.config/agildo/compositor.json")
                options: [qsTr("Lâmpada mágica"), qsTr("Achatar")]
                controlEnabled: compositorSettings.connected
                currentIndex: compositorSettings.minimizeEffect === 1 ? 1 : 0
                onSelected: function(idx) {
                    compositorSettings.setMinimizeEffect(idx)
                }
            }

            // Palco de previa em loop
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 196
                radius: Theme.radiusMd
                color: Theme.dark ? "#131720" : "#DCE6F4"
                border.width: 1
                border.color: Theme.cardBorder
                clip: true

                // Mini barra superior
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 18
                    color: Theme.dark ? Qt.rgba(0.12, 0.14, 0.19, 0.9) : Qt.rgba(1, 1, 1, 0.72)

                    Text {
                        anchors.centerIn: parent
                        text: root.isSquash ? qsTr("Prévia: Achatar (Squash)") : qsTr("Prévia: Lâmpada mágica")
                        color: Theme.textSecondary
                        font.pixelSize: 10
                        font.weight: Font.Medium
                    }
                }

                // Mini janela animada
                Item {
                    id: stage
                    anchors.fill: parent
                    anchors.topMargin: 24
                    anchors.bottomMargin: 38

                    Rectangle {
                        id: demoWindow
                        readonly property real p: Theme.reduceMotion ? 0.0 : root.animProgress
                        readonly property real targetScaleX: root.isSquash ? (1.0 - 0.12 * p) : (1.0 - 0.78 * p)
                        readonly property real targetScaleY: root.isSquash ? (1.0 - 0.88 * p) : (1.0 - 0.82 * p)

                        width: 190
                        height: 112
                        x: (stage.width - width) / 2 + (root.isSquash ? 0 : 12 * p)
                        y: (stage.height - height) / 2 + (root.isSquash ? (52 * p) : (72 * p))
                        radius: 8
                        color: Theme.cardBg
                        border.width: 1
                        border.color: Theme.cardBorder
                        opacity: 1.0 - 0.78 * p
                        transformOrigin: root.isSquash ? Item.Bottom : Item.BottomRight
                        scale: Math.min(targetScaleX, targetScaleY)

                        // Nota: escala nao uniforme e visivel quando transform usa Scale separado:
                        transform: Scale {
                            origin.x: demoWindow.width / 2
                            origin.y: demoWindow.height
                            xScale: demoWindow.targetScaleX
                            yScale: demoWindow.targetScaleY
                        }

                        // Cabecalho macOS simulado
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            height: 22
                            radius: 8
                            color: Theme.controlBg

                            Row {
                                anchors.left: parent.left
                                anchors.leftMargin: 8
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 5
                                Rectangle { width: 8; height: 8; radius: 4; color: "#FF5F56" }
                                Rectangle { width: 8; height: 8; radius: 4; color: "#FFBD2E" }
                                Rectangle { width: 8; height: 8; radius: 4; color: "#27C93F" }
                            }
                        }

                        Column {
                            anchors.centerIn: parent
                            anchors.verticalCenterOffset: 8
                            spacing: 6
                            Rectangle { width: 132; height: 8; radius: 4; color: Theme.accentSoft }
                            Rectangle { width: 96; height: 8; radius: 4; color: Theme.controlBg }
                        }
                    }
                }

                // Mini Dock na base
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 8
                    width: 120
                    height: 24
                    radius: 10
                    color: Theme.dark ? Qt.rgba(1, 1, 1, 0.14) : Qt.rgba(1, 1, 1, 0.85)
                    border.width: 1
                    border.color: Theme.cardBorder

                    Row {
                        anchors.centerIn: parent
                        spacing: 8
                        Rectangle { width: 14; height: 14; radius: 4; color: "#0A84FF" }
                        Rectangle { width: 14; height: 14; radius: 4; color: "#30D158" }
                        Rectangle { width: 14; height: 14; radius: 4; color: "#FF9F0A" }
                        Rectangle { width: 14; height: 14; radius: 4; color: "#BF5AF2" }
                    }
                }
            }

            SettingsRow {
                title: qsTr("Reprodução da prévia")
                description: Theme.reduceMotion
                             ? qsTr("Pausada porque \"Reduzir movimento\" está ativo")
                             : qsTr("Demonstração contínua de minimizar e restaurar")

                Button {
                    id: togglePreviewBtn
                    text: root.previewPlaying ? qsTr("Pausar prévia") : qsTr("Reproduzir prévia")
                    enabled: !Theme.reduceMotion
                    onClicked: root.previewPlaying = !root.previewPlaying
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: togglePreviewBtn.hovered ? Theme.controlHoverBg : Theme.controlBg
                        border.width: 1
                        border.color: Theme.controlBorder
                        opacity: togglePreviewBtn.enabled ? 1.0 : 0.45
                    }
                    contentItem: Text {
                        text: togglePreviewBtn.text
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontHint
                        leftPadding: 10
                        rightPadding: 10
                        topPadding: 5
                        bottomPadding: 5
                    }
                }
            }

            ToggleRow {
                title: qsTr("Reduzir movimento na interface")
                description: qsTr("Desativa transições entre páginas e animações dentro do aplicativo de configurações")
                showDivider: false
                checked: systemInfo.reduceMotion
                onToggled: function(val) {
                    systemInfo.reduceMotion = val
                }
            }
        }
    }
}
