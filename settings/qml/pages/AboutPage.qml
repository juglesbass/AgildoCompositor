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

        SectionHeader {
            title: qsTr("Sobre o Sistema")
            subtitle: qsTr("Informações do aplicativo de configurações e estado da conexão Wayland.")
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Aplicativo")
                Text {
                    text: "agildo-settings " + appVersion
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.Medium
                }
            }

            SettingsRow {
                title: qsTr("Protocolo de configurações")
                Text {
                    text: "agildo_settings_v1"
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: qsTr("Estado da conexão")
                showDivider: false
                Text {
                    text: compositorSettings.connected
                          ? (compositorSettings.ready ? qsTr("Conectado e sincronizado") : qsTr("Conectado"))
                          : qsTr("Desconectado")
                    color: compositorSettings.connected ? Theme.success : Theme.warning
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.DemiBold
                }
            }
        }
    }
}
