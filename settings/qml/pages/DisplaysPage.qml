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
            title: qsTr("Telas e Escala XWayland")
            subtitle: qsTr("Gerenciamento de monitores, escala global e regras por aplicativo X11/Steam.")
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Escala lógica global")
                description: qsTr("Fator de escala ativo nas saídas do compositor")
                Text {
                    text: compositorSettings.scalePercent + "%"
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.DemiBold
                }
            }

            SettingsRow {
                title: qsTr("Escala padrão XWayland")
                description: qsTr("0% = Automático; valores de 50% a 300% aplicam escala dedicada")
                Text {
                    text: compositorSettings.xwaylandDefaultScale === 0
                          ? qsTr("Automático")
                          : (compositorSettings.xwaylandDefaultScale + "%")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
            }

            SettingsRow {
                title: qsTr("Regras por aplicativo XWayland")
                description: qsTr("Regras individuais carregadas de compositor.json")
                showDivider: false
                Text {
                    text: qsTr("%1 regra(s)").arg(compositorSettings.xwaylandScaleRules.length)
                    color: Theme.accent
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.Medium
                }
            }
        }

        SectionHeader {
            title: qsTr("Fase 2.3")
            subtitle: qsTr("O controle completo de saídas (zwlr_output_manager_v1) e o editor CRUD das regras XWayland entram na Fase 2.3.")
        }
    }
}
