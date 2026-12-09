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
            title: qsTr("Efeitos de Janela")
            subtitle: qsTr("Transições nativas do AgildoCompositor ao minimizar e restaurar janelas.")
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Efeito de minimização ativo")
                description: qsTr("Sincronizado em tempo real com o compositor")
                showDivider: false
                Text {
                    text: compositorSettings.minimizeEffect === 1
                          ? qsTr("Achatar (Squash)")
                          : qsTr("Lâmpada mágica")
                    color: Theme.accent
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.DemiBold
                }
            }
        }
    }
}
