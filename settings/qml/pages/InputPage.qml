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
            title: qsTr("Mouse, Touchpad e Teclado")
            subtitle: qsTr("Sensibilidade do ponteiro libinput, rolagem, mapa XKB e repetição de teclas.")
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Velocidade do ponteiro")
                description: qsTr("Faixa de -100% a +100%")
                Text {
                    text: (compositorSettings.pointerSpeed >= 0 ? "+" : "") + compositorSettings.pointerSpeed + "%"
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: qsTr("Perfil de aceleração")
                Text {
                    text: compositorSettings.pointerAccelProfile === 1 ? qsTr("Plano (Flat)") : qsTr("Adaptativo")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: qsTr("Rolagem natural e toque")
                showDivider: false
                Text {
                    text: (compositorSettings.naturalScroll ? qsTr("Rolagem natural ON") : qsTr("Rolagem natural OFF"))
                          + " · "
                          + (compositorSettings.tapToClick ? qsTr("Toque ON") : qsTr("Toque OFF"))
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontHint
                }
            }
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Layout e variante do teclado")
                Text {
                    text: compositorSettings.keyboardVariant.length > 0
                          ? (compositorSettings.keyboardLayout + " (" + compositorSettings.keyboardVariant + ")")
                          : compositorSettings.keyboardLayout
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: qsTr("Repetição de teclas")
                description: qsTr("Taxa e atraso inicial em milissegundos")
                showDivider: false
                Text {
                    text: qsTr("%1 teclas/s · %2 ms").arg(compositorSettings.repeatRate).arg(compositorSettings.repeatDelay)
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }
        }
    }
}
