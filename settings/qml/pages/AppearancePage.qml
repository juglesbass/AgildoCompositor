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
            title: qsTr("Aparência e Papel de Parede")
            subtitle: qsTr("Tema do sistema, ícones, ponteiro do mouse e papel de parede.")
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Tema do cursor ativo")
                description: qsTr("Valor sincronizado pelo protocolo agildo_settings_v1")
                Text {
                    text: compositorSettings.cursorTheme.length > 0 ? compositorSettings.cursorTheme : qsTr("Padrão")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: qsTr("Tamanho do cursor")
                description: qsTr("Dimensão em pixels aplicada pelo compositor")
                Text {
                    text: compositorSettings.cursorSize + " px"
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: qsTr("Papel de parede")
                description: compositorSettings.wallpaperPath.length > 0 ? compositorSettings.wallpaperPath : qsTr("Nenhum arquivo configurado")
                showDivider: false
                Text {
                    text: compositorSettings.wallpaperPath.length > 0 ? qsTr("Configurado") : qsTr("Padrão")
                    color: Theme.accent
                    font.pixelSize: Theme.fontHint
                    font.weight: Font.Medium
                }
            }
        }

        SectionHeader {
            title: qsTr("Fase 2.3")
            subtitle: qsTr("Os seletores completos de tema claro/escuro, GTK/Qt, ícones, cursor e grade de papéis de parede serão conectados na próxima etapa.")
        }
    }
}
