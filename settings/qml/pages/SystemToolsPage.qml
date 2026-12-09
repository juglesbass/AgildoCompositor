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
            title: qsTr("Som, Rede e Bluetooth")
            subtitle: qsTr("Atalhos para utilitários do sistema disponíveis nesta máquina.")
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Controle de Volume")
                description: qsTr("Mixer PipeWire/PulseAudio (pavucontrol)")
                Text {
                    text: qsTr("Disponível na Fase 2.3")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontHint
                }
            }

            SettingsRow {
                title: qsTr("Conexões de Rede")
                description: qsTr("NetworkManager (nm-connection-editor)")
                Text {
                    text: qsTr("Disponível na Fase 2.3")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontHint
                }
            }

            SettingsRow {
                title: qsTr("Bluetooth")
                description: qsTr("Gerenciador de dispositivos (blueman-manager)")
                showDivider: false
                Text {
                    text: qsTr("Disponível na Fase 2.3")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontHint
                }
            }
        }
    }
}
