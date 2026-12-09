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
            subtitle: qsTr("Abre as ferramentas gráficas nativas instaladas neste sistema.")
        }

        SettingsCard {
            visible: systemInfo.hasAnySystemTool

            SettingsRow {
                visible: systemInfo.hasPavucontrol
                title: qsTr("Controle de Volume")
                description: qsTr("Mixer PipeWire / PulseAudio (pavucontrol)")
                showDivider: systemInfo.hasNmConnectionEditor || systemInfo.hasBluemanManager

                Button {
                    id: openAudioBtn
                    text: qsTr("Abrir Som…")
                    onClicked: systemInfo.launchTool("pavucontrol")
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: Theme.accent
                        opacity: openAudioBtn.hovered ? 0.9 : 1.0
                    }
                    contentItem: Text {
                        text: openAudioBtn.text
                        color: Theme.accentText
                        font.pixelSize: Theme.fontHint
                        font.weight: Font.DemiBold
                        leftPadding: 12
                        rightPadding: 12
                        topPadding: 5
                        bottomPadding: 5
                    }
                }
            }

            SettingsRow {
                visible: systemInfo.hasNmConnectionEditor
                title: qsTr("Conexões de Rede")
                description: qsTr("Perfis Wi-Fi, Ethernet e VPN (nm-connection-editor)")
                showDivider: systemInfo.hasBluemanManager

                Button {
                    id: openNetBtn
                    text: qsTr("Abrir Rede…")
                    onClicked: systemInfo.launchTool("nm-connection-editor")
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: Theme.accent
                        opacity: openNetBtn.hovered ? 0.9 : 1.0
                    }
                    contentItem: Text {
                        text: openNetBtn.text
                        color: Theme.accentText
                        font.pixelSize: Theme.fontHint
                        font.weight: Font.DemiBold
                        leftPadding: 12
                        rightPadding: 12
                        topPadding: 5
                        bottomPadding: 5
                    }
                }
            }

            SettingsRow {
                visible: systemInfo.hasBluemanManager
                title: qsTr("Bluetooth")
                description: qsTr("Pareamento e dispositivos Bluetooth (blueman-manager)")
                showDivider: false

                Button {
                    id: openBtBtn
                    text: qsTr("Abrir Bluetooth…")
                    onClicked: systemInfo.launchTool("blueman-manager")
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: Theme.accent
                        opacity: openBtBtn.hovered ? 0.9 : 1.0
                    }
                    contentItem: Text {
                        text: openBtBtn.text
                        color: Theme.accentText
                        font.pixelSize: Theme.fontHint
                        font.weight: Font.DemiBold
                        leftPadding: 12
                        rightPadding: 12
                        topPadding: 5
                        bottomPadding: 5
                    }
                }
            }
        }

        SettingsCard {
            visible: !systemInfo.hasAnySystemTool
            SettingsRow {
                title: qsTr("Nenhuma ferramenta auxiliar encontrada")
                description: qsTr("Instale pavucontrol, nm-connection-editor ou blueman para gerenciar áudio, rede e Bluetooth por aqui.")
                showDivider: false
            }
        }
    }
}
