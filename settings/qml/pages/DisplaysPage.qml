import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    contentWidth: availableWidth
    clip: true

    property int selectedHeadIndex: 0
    property bool editEnabled: true
    property int editModeIndex: 0
    property int editPosX: 0
    property int editPosY: 0
    property int editTransform: 0
    property string displayFeedback: ""
    property bool displayFeedbackError: false

    // CRUD de regras XWayland
    property int ruleMatchType: 0
    property string rulePattern: ""
    property int ruleScaleIndex: 3 // 150%

    readonly property var xwaylandScaleOptions: [
        { label: qsTr("Automático (0%)"), value: 0 },
        { label: "100%", value: 100 },
        { label: "125%", value: 125 },
        { label: "150%", value: 150 },
        { label: "175%", value: 175 },
        { label: "200%", value: 200 },
        { label: "225%", value: 225 },
        { label: "250%", value: 250 },
        { label: "300%", value: 300 }
    ]

    readonly property var matchTypeOptions: [
        { label: qsTr("Classe (WM_CLASS)"), value: 0 },
        { label: qsTr("Instância (instance)"), value: 1 },
        { label: qsTr("Título da janela"), value: 2 }
    ]

    readonly property var transformOptions: [
        qsTr("Normal (0°)"),
        qsTr("90°"),
        qsTr("180°"),
        qsTr("270°"),
        qsTr("Espelhada"),
        qsTr("Espelhada 90°"),
        qsTr("Espelhada 180°"),
        qsTr("Espelhada 270°")
    ]

    function scaleOptionIndex(scaleVal) {
        for (let i = 0; i < xwaylandScaleOptions.length; ++i) {
            if (xwaylandScaleOptions[i].value === scaleVal) {
                return i
            }
        }
        return 0
    }

    function syncHeadDraft() {
        const heads = outputManager.heads
        if (!heads || heads.length === 0) {
            return
        }
        if (selectedHeadIndex < 0 || selectedHeadIndex >= heads.length) {
            selectedHeadIndex = 0
        }
        const h = heads[selectedHeadIndex]
        editEnabled = Boolean(h.enabled)
        editModeIndex = Math.max(0, Number(h.currentModeIndex || 0))
        editPosX = Number(h.x || 0)
        editPosY = Number(h.y || 0)
        editTransform = Math.max(0, Math.min(7, Number(h.transform || 0)))
    }

    Component.onCompleted: syncHeadDraft()

    Connections {
        target: outputManager
        function onHeadsChanged() {
            root.syncHeadDraft()
        }
        function onApplySucceeded() {
            root.displayFeedback = ""
            root.displayFeedbackError = false
            confirmDialog.openCountdown(
                qsTr("Confirmar configuração de tela"),
                qsTr("A nova resolução/posição foi aplicada. Deseja manter esta configuração?"),
                15
            )
        }
        function onApplyFailed(message) {
            root.displayFeedback = message
            root.displayFeedbackError = true
        }
    }

    ConfirmCountdownDialog {
        id: confirmDialog
        onConfirmed: {
            outputManager.confirmPendingChanges()
            root.displayFeedback = qsTr("Configuração de tela confirmada.")
            root.displayFeedbackError = false
        }
        onReverted: {
            outputManager.revertPendingChanges()
            root.displayFeedback = qsTr("Configuração anterior restaurada automaticamente.")
            root.displayFeedbackError = false
        }
    }

    ColumnLayout {
        width: root.availableWidth
        spacing: Theme.spaceLg

        SectionHeader {
            title: qsTr("Escala Global da Sessão")
            subtitle: qsTr("Dono único da escala lógica: aplicada ao vivo em painéis, janelas Wayland, blur e cálculos XWayland.")
        }

        SettingsCard {
            SliderRow {
                title: qsTr("Escala da interface")
                description: qsTr("Faixa de 100% a 300% controlada exclusivamente por agildo_settings_v1")
                from: 100
                to: 300
                stepSize: 25
                suffix: "%"
                controlEnabled: compositorSettings.connected
                value: compositorSettings.scalePercent
                onMoved: function(val) {
                    compositorSettings.setOutputScale(Math.round(val))
                }
            }

            SettingsRow {
                title: qsTr("Predefinições rápidas")
                showDivider: false

                Repeater {
                    model: [100, 125, 150, 200, 225]
                    delegate: Button {
                        id: presetBtn
                        required property int modelData
                        readonly property bool activeScale: compositorSettings.scalePercent === modelData
                        text: modelData + "%"
                        enabled: compositorSettings.connected
                        onClicked: compositorSettings.setOutputScale(modelData)

                        background: Rectangle {
                            radius: Theme.radiusSm
                            color: presetBtn.activeScale
                                   ? Theme.accent
                                   : (presetBtn.hovered ? Theme.controlHoverBg : Theme.controlBg)
                            border.width: 1
                            border.color: presetBtn.activeScale ? Theme.accent : Theme.controlBorder
                        }
                        contentItem: Text {
                            text: presetBtn.text
                            color: presetBtn.activeScale ? Theme.accentText : Theme.textPrimary
                            font.pixelSize: Theme.fontHint
                            font.weight: presetBtn.activeScale ? Font.DemiBold : Font.Normal
                            leftPadding: 10
                            rightPadding: 10
                            topPadding: 5
                            bottomPadding: 5
                        }
                    }
                }
            }
        }

        SectionHeader {
            title: qsTr("Monitores e Topologia")
            subtitle: qsTr("Gerenciado via zwlr_output_manager_v1 (resolução, taxa de atualização, posição e rotação) com reversão segura em 15 s.")
        }

        SettingsCard {
            visible: !outputManager.available || outputManager.heads.length === 0
            SettingsRow {
                title: qsTr("Saídas Wayland indisponíveis")
                description: qsTr("Nenhuma saída reportada por zwlr_output_manager_v1 nesta sessão.")
                showDivider: false
                Button {
                    id: reconOutBtn
                    text: qsTr("Reconectar")
                    onClicked: outputManager.reconnect()
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: reconOutBtn.hovered ? Theme.controlHoverBg : Theme.controlBg
                        border.width: 1
                        border.color: Theme.controlBorder
                    }
                    contentItem: Text {
                        text: reconOutBtn.text
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontHint
                        leftPadding: 10
                        rightPadding: 10
                        topPadding: 5
                        bottomPadding: 5
                    }
                }
            }
        }

        SettingsCard {
            visible: outputManager.available && outputManager.heads.length > 0

            // Mapa visual das saidas
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 110
                radius: Theme.radiusMd
                color: Theme.controlBg
                border.width: 1
                border.color: Theme.controlBorder
                clip: true

                Row {
                    anchors.centerIn: parent
                    spacing: Theme.spaceMd

                    Repeater {
                        model: outputManager.heads
                        delegate: Rectangle {
                            id: monBox
                            required property int index
                            required property var modelData
                            readonly property bool isSelected: root.selectedHeadIndex === index

                            width: 170
                            height: 76
                            radius: Theme.radiusSm
                            color: isSelected ? Theme.accentSoft : Theme.cardBg
                            border.width: isSelected ? 2 : 1
                            border.color: isSelected ? Theme.accent : Theme.cardBorder

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 8
                                spacing: 2

                                Text {
                                    text: monBox.modelData.name
                                    color: Theme.textPrimary
                                    font.pixelSize: Theme.fontBody
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: monBox.modelData.enabled
                                          ? (monBox.modelData.currentWidth + "×" + monBox.modelData.currentHeight)
                                          : qsTr("Desativado")
                                    color: monBox.modelData.enabled ? Theme.textSecondary : Theme.warning
                                    font.pixelSize: Theme.fontHint
                                }
                                Text {
                                    text: "(" + monBox.modelData.x + ", " + monBox.modelData.y + ")"
                                    color: Theme.textMuted
                                    font.pixelSize: 11
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    root.selectedHeadIndex = monBox.index
                                    root.syncHeadDraft()
                                }
                            }
                        }
                    }
                }
            }

            ToggleRow {
                title: qsTr("Monitor ativo")
                description: outputManager.heads.length > 0
                             ? (outputManager.heads[root.selectedHeadIndex].name + " — " + (outputManager.heads[root.selectedHeadIndex].description || qsTr("Saída de vídeo")))
                             : ""
                checked: root.editEnabled
                controlEnabled: outputManager.heads.length > 1
                onToggled: function(val) {
                    root.editEnabled = val
                }
            }

            ComboRow {
                title: qsTr("Resolução e taxa de atualização")
                model: outputManager.heads.length > 0 ? outputManager.heads[root.selectedHeadIndex].modes : []
                textRole: "label"
                currentIndex: root.editModeIndex
                controlEnabled: root.editEnabled
                onActivated: function(idx) {
                    root.editModeIndex = idx
                }
            }

            SettingsRow {
                title: qsTr("Posição lógica (X, Y)")
                description: qsTr("Coordenadas no layout multi-monitor")

                Text {
                    text: "X:"
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontHint
                }
                SpinBox {
                    from: -8000
                    to: 8000
                    stepSize: 10
                    editable: true
                    value: root.editPosX
                    onValueModified: root.editPosX = value
                }
                Text {
                    text: "Y:"
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontHint
                }
                SpinBox {
                    from: -8000
                    to: 8000
                    stepSize: 10
                    editable: true
                    value: root.editPosY
                    onValueModified: root.editPosY = value
                }
            }

            ComboRow {
                title: qsTr("Orientação / Rotação")
                model: root.transformOptions
                currentIndex: root.editTransform
                onActivated: function(idx) {
                    root.editTransform = idx
                }
            }

            SettingsRow {
                title: qsTr("Aplicar alterações do monitor")
                description: root.displayFeedback.length > 0
                             ? root.displayFeedback
                             : qsTr("Solicitará confirmação dentro de 15 segundos após aplicar.")
                showDivider: false

                Button {
                    id: resetDraftBtn
                    text: qsTr("Restaurar leitura")
                    onClicked: root.syncHeadDraft()
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: resetDraftBtn.hovered ? Theme.controlHoverBg : Theme.controlBg
                        border.width: 1
                        border.color: Theme.controlBorder
                    }
                    contentItem: Text {
                        text: resetDraftBtn.text
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontHint
                        leftPadding: 10
                        rightPadding: 10
                        topPadding: 5
                        bottomPadding: 5
                    }
                }

                Button {
                    id: applyDisplayBtn
                    text: qsTr("Aplicar tela")
                    onClicked: {
                        if (outputManager.heads.length > 0) {
                            const hName = outputManager.heads[root.selectedHeadIndex].name
                            outputManager.applyHeadConfig(
                                hName, root.editEnabled, root.editModeIndex,
                                root.editPosX, root.editPosY, root.editTransform
                            )
                        }
                    }
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: Theme.accent
                        opacity: applyDisplayBtn.hovered ? 0.9 : 1.0
                    }
                    contentItem: Text {
                        text: applyDisplayBtn.text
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

        SectionHeader {
            title: qsTr("Escala XWayland e Regras por Aplicativo")
            subtitle: qsTr("Ajuste a escala de apps X11 (como Steam em 150%/200%) mantendo jogos (steam_app_*) em 100%.")
        }

        SettingsCard {
            ComboRow {
                title: qsTr("Escala padrão XWayland")
                description: qsTr("Usada para janelas X11 sem regra específica")
                model: root.xwaylandScaleOptions
                textRole: "label"
                controlEnabled: compositorSettings.connected
                currentIndex: root.scaleOptionIndex(compositorSettings.xwaylandDefaultScale)
                onActivated: function(idx) {
                    if (idx >= 0 && idx < root.xwaylandScaleOptions.length) {
                        compositorSettings.setXwaylandDefaultScale(root.xwaylandScaleOptions[idx].value)
                    }
                }
            }

            SettingsRow {
                title: qsTr("Atalhos comuns para Steam e Jogos")
                description: qsTr("Aplica rapidamente regras recomendadas em telas HiDPI")
                showDivider: false

                Button {
                    id: steam150Btn
                    text: qsTr("Steam 150%")
                    enabled: compositorSettings.connected
                    onClicked: compositorSettings.setXwaylandScaleRule(0, "steam", 150)
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: steam150Btn.hovered ? Theme.controlHoverBg : Theme.controlBg
                        border.width: 1
                        border.color: Theme.controlBorder
                    }
                    contentItem: Text {
                        text: steam150Btn.text
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontHint
                        leftPadding: 8
                        rightPadding: 8
                        topPadding: 4
                        bottomPadding: 4
                    }
                }

                Button {
                    id: steam200Btn
                    text: qsTr("Steam 200%")
                    enabled: compositorSettings.connected
                    onClicked: compositorSettings.setXwaylandScaleRule(0, "steam", 200)
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: steam200Btn.hovered ? Theme.controlHoverBg : Theme.controlBg
                        border.width: 1
                        border.color: Theme.controlBorder
                    }
                    contentItem: Text {
                        text: steam200Btn.text
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontHint
                        leftPadding: 8
                        rightPadding: 8
                        topPadding: 4
                        bottomPadding: 4
                    }
                }

                Button {
                    id: games100Btn
                    text: qsTr("Jogos Steam 100%")
                    enabled: compositorSettings.connected
                    onClicked: compositorSettings.setXwaylandScaleRule(0, "steam_app_*", 100)
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: games100Btn.hovered ? Theme.controlHoverBg : Theme.controlBg
                        border.width: 1
                        border.color: Theme.controlBorder
                    }
                    contentItem: Text {
                        text: games100Btn.text
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontHint
                        leftPadding: 8
                        rightPadding: 8
                        topPadding: 4
                        bottomPadding: 4
                    }
                }
            }
        }

        SettingsCard {
            SettingsRow {
                title: qsTr("Nova regra ou edição")
                description: qsTr("Correspondência sem diferenciar maiúsculas; aceita curinga *")
                showDivider: true

                ComboBox {
                    id: matchTypeCombo
                    implicitWidth: 165
                    implicitHeight: 30
                    model: root.matchTypeOptions
                    textRole: "label"
                    currentIndex: root.ruleMatchType
                    onActivated: function(idx) { root.ruleMatchType = idx }
                }

                TextField {
                    id: patternField
                    implicitWidth: 170
                    implicitHeight: 30
                    placeholderText: qsTr("Ex.: steam_app_*")
                    placeholderTextColor: Theme.textMuted
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBody
                    text: root.rulePattern
                    onTextChanged: root.rulePattern = text
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: Theme.controlBg
                        border.width: 1
                        border.color: patternField.activeFocus ? Theme.accent : Theme.controlBorder
                    }
                }

                ComboBox {
                    id: ruleScaleCombo
                    implicitWidth: 135
                    implicitHeight: 30
                    model: root.xwaylandScaleOptions
                    textRole: "label"
                    currentIndex: root.ruleScaleIndex
                    onActivated: function(idx) { root.ruleScaleIndex = idx }
                }

                Button {
                    id: saveRuleBtn
                    text: qsTr("Salvar")
                    enabled: compositorSettings.connected && root.rulePattern.trim().length > 0
                    onClicked: {
                        const scaleVal = root.xwaylandScaleOptions[root.ruleScaleIndex].value
                        compositorSettings.setXwaylandScaleRule(root.ruleMatchType, root.rulePattern.trim(), scaleVal)
                        root.rulePattern = ""
                    }
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: Theme.accent
                        opacity: saveRuleBtn.enabled ? 1.0 : 0.45
                    }
                    contentItem: Text {
                        text: saveRuleBtn.text
                        color: Theme.accentText
                        font.pixelSize: Theme.fontHint
                        font.weight: Font.DemiBold
                        leftPadding: 10
                        rightPadding: 10
                        topPadding: 5
                        bottomPadding: 5
                    }
                }
            }

            SettingsRow {
                title: qsTr("Regras configuradas (%1)").arg(compositorSettings.xwaylandScaleRules.length)
                description: compositorSettings.xwaylandScaleRules.length === 0
                             ? qsTr("Nenhuma regra por aplicativo cadastrada em compositor.json.")
                             : qsTr("As regras são aplicadas instantaneamente em janelas XWayland abertas.")
                showDivider: compositorSettings.xwaylandScaleRules.length > 0

                Button {
                    id: clearRulesBtn
                    visible: compositorSettings.xwaylandScaleRules.length > 0
                    text: qsTr("Limpar todas")
                    enabled: compositorSettings.connected
                    onClicked: compositorSettings.clearXwaylandScaleRules()
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: clearRulesBtn.hovered ? Qt.rgba(239 / 255, 68 / 255, 68 / 255, 0.16) : Theme.controlBg
                        border.width: 1
                        border.color: Theme.danger
                    }
                    contentItem: Text {
                        text: clearRulesBtn.text
                        color: Theme.danger
                        font.pixelSize: Theme.fontHint
                        leftPadding: 10
                        rightPadding: 10
                        topPadding: 5
                        bottomPadding: 5
                    }
                }
            }

            Repeater {
                model: compositorSettings.xwaylandScaleRules

                delegate: SettingsRow {
                    id: ruleItem
                    required property int index
                    required property var modelData
                    title: modelData.pattern
                    description: qsTr("Tipo: %1 · Escala: %2")
                                 .arg(modelData.matchTypeName)
                                 .arg(modelData.scalePercent === 0 ? qsTr("Automático") : (modelData.scalePercent + "%"))
                    showDivider: index < compositorSettings.xwaylandScaleRules.length - 1

                    Button {
                        id: editRuleBtn
                        text: qsTr("Editar")
                        onClicked: {
                            root.ruleMatchType = ruleItem.modelData.matchType
                            root.rulePattern = ruleItem.modelData.pattern
                            root.ruleScaleIndex = root.scaleOptionIndex(ruleItem.modelData.scalePercent)
                        }
                        background: Rectangle {
                            radius: Theme.radiusSm
                            color: editRuleBtn.hovered ? Theme.controlHoverBg : Theme.controlBg
                            border.width: 1
                            border.color: Theme.controlBorder
                        }
                        contentItem: Text {
                            text: editRuleBtn.text
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontHint
                            leftPadding: 8
                            rightPadding: 8
                            topPadding: 4
                            bottomPadding: 4
                        }
                    }

                    Button {
                        id: delRuleBtn
                        text: qsTr("Remover")
                        enabled: compositorSettings.connected
                        onClicked: compositorSettings.removeXwaylandScaleRule(
                                       ruleItem.modelData.matchType, ruleItem.modelData.pattern)
                        background: Rectangle {
                            radius: Theme.radiusSm
                            color: delRuleBtn.hovered ? Qt.rgba(239 / 255, 68 / 255, 68 / 255, 0.16) : Theme.controlBg
                            border.width: 1
                            border.color: Theme.controlBorder
                        }
                        contentItem: Text {
                            text: delRuleBtn.text
                            color: Theme.danger
                            font.pixelSize: Theme.fontHint
                            leftPadding: 8
                            rightPadding: 8
                            topPadding: 4
                            bottomPadding: 4
                        }
                    }
                }
            }
        }
    }
}
