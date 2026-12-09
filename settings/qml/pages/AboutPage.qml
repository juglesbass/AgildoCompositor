import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    contentWidth: availableWidth
    clip: true

    ColumnLayout {
        width: root.availableWidth
        spacing: Theme.spaceLg

        SettingsCard {
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spaceLg

                Image {
                    source: "qrc:/icons/agildo-settings.svg"
                    sourceSize.width: 56
                    sourceSize.height: 56
                    Layout.preferredWidth: 56
                    Layout.preferredHeight: 56
                    smooth: true
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 3

                    Text {
                        text: "AgildoCompositor"
                        color: Theme.textPrimary
                        font.pixelSize: 18
                        font.weight: Font.DemiBold
                    }

                    Text {
                        text: qsTr("Configurações do Sistema · Versão %1").arg(appVersion)
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontBody
                    }
                }
            }
        }

        SectionHeader {
            title: qsTr("Hardware e Sistema")
            subtitle: qsTr("Dados detectados automaticamente no ambiente atual.")
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Sistema operacional")
                Text {
                    text: systemInfo.osName
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: qsTr("Kernel e arquitetura")
                Text {
                    text: systemInfo.kernelVersion + " (" + systemInfo.architecture + ")"
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: qsTr("Placa de vídeo (GPU)")
                Text {
                    text: systemInfo.gpuName
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                    elide: Text.ElideMiddle
                    Layout.maximumWidth: 380
                }
            }

            SettingsRow {
                title: qsTr("Driver de vídeo DRM")
                Text {
                    text: systemInfo.gpuDriver
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: qsTr("Versão do Qt")
                showDivider: false
                Text {
                    text: systemInfo.qtVersion
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }
        }

        SectionHeader {
            title: qsTr("Sessão Wayland")
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Display Wayland")
                Text {
                    text: systemInfo.waylandDisplay + " (" + systemInfo.desktopSession + ")"
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: "agildo_settings_v1"
                Text {
                    text: compositorSettings.connected
                          ? (compositorSettings.ready ? qsTr("Conectado e sincronizado") : qsTr("Conectado"))
                          : qsTr("Desconectado")
                    color: compositorSettings.connected ? Theme.success : Theme.warning
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.DemiBold
                }
            }

            SettingsRow {
                title: "zwlr_output_manager_v1"
                showDivider: false
                Text {
                    text: outputManager.available
                          ? qsTr("Disponível (%1 monitor(es))").arg(outputManager.heads.length)
                          : qsTr("Indisponível")
                    color: outputManager.available ? Theme.success : Theme.warning
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.DemiBold
                }
            }
        }
    }
}
