import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    contentWidth: availableWidth
    clip: true

    readonly property var keyboardLayouts: {
        const base = [
            { id: "br", label: qsTr("Português (Brasil) — br") },
            { id: "us", label: qsTr("Inglês (EUA) — us") },
            { id: "pt", label: qsTr("Português (Portugal) — pt") },
            { id: "es", label: qsTr("Espanhol — es") },
            { id: "de", label: qsTr("Alemão — de") },
            { id: "fr", label: qsTr("Francês — fr") },
            { id: "gb", label: qsTr("Inglês (Reino Unido) — gb") },
            { id: "it", label: qsTr("Italiano — it") }
        ]
        const cur = compositorSettings.keyboardLayout
        if (cur && cur.length > 0) {
            for (let i = 0; i < base.length; ++i) {
                if (base[i].id === cur) {
                    return base
                }
            }
            base.push({ id: cur, label: cur })
        }
        return base
    }

    readonly property var keyboardVariants: {
        const base = [
            { id: "", label: qsTr("Padrão") },
            { id: "abnt2", label: "ABNT2" },
            { id: "intl", label: qsTr("Internacional (intl)") },
            { id: "altgr-intl", label: "AltGr International" },
            { id: "nodeadkeys", label: qsTr("Sem teclas mortas") },
            { id: "dvorak", label: "Dvorak" }
        ]
        const cur = compositorSettings.keyboardVariant
        if (cur && cur.length > 0) {
            for (let i = 0; i < base.length; ++i) {
                if (base[i].id === cur) {
                    return base
                }
            }
            base.push({ id: cur, label: cur })
        }
        return base
    }

    function indexInList(listModel, idVal) {
        for (let i = 0; i < listModel.length; ++i) {
            if (listModel[i].id === idVal) {
                return i
            }
        }
        return 0
    }

    ColumnLayout {
        width: root.availableWidth
        spacing: Theme.spaceLg

        SectionHeader {
            title: qsTr("Mouse e Touchpad")
            subtitle: qsTr("Sensibilidade, aceleração e gestos aplicados ao vivo via libinput.")
        }

        SettingsCard {
            SliderRow {
                title: qsTr("Velocidade do ponteiro")
                description: qsTr("Ajuste fino de -100% a +100%")
                from: -100
                to: 100
                stepSize: 5
                suffix: "%"
                controlEnabled: compositorSettings.connected
                value: compositorSettings.pointerSpeed
                onMoved: function(val) {
                    compositorSettings.setPointerConfig(
                        Math.round(val),
                        compositorSettings.pointerAccelProfile,
                        compositorSettings.naturalScroll,
                        compositorSettings.tapToClick
                    )
                }
            }

            SegmentedRow {
                title: qsTr("Perfil de aceleração")
                description: qsTr("Adaptativo acompanha a velocidade da mão; Plano mantém resposta linear 1:1")
                options: [qsTr("Adaptativo"), qsTr("Plano")]
                controlEnabled: compositorSettings.connected
                currentIndex: compositorSettings.pointerAccelProfile === 1 ? 1 : 0
                onSelected: function(idx) {
                    compositorSettings.setPointerConfig(
                        compositorSettings.pointerSpeed,
                        idx,
                        compositorSettings.naturalScroll,
                        compositorSettings.tapToClick
                    )
                }
            }

            ToggleRow {
                title: qsTr("Rolagem natural")
                description: qsTr("Inverte o sentido da rolagem no touchpad e na roda do mouse")
                controlEnabled: compositorSettings.connected
                checked: compositorSettings.naturalScroll
                onToggled: function(val) {
                    compositorSettings.setPointerConfig(
                        compositorSettings.pointerSpeed,
                        compositorSettings.pointerAccelProfile,
                        val,
                        compositorSettings.tapToClick
                    )
                }
            }

            ToggleRow {
                title: qsTr("Toque para clicar")
                description: qsTr("Permite clicar tocando levemente no touchpad")
                showDivider: false
                controlEnabled: compositorSettings.connected
                checked: compositorSettings.tapToClick
                onToggled: function(val) {
                    compositorSettings.setPointerConfig(
                        compositorSettings.pointerSpeed,
                        compositorSettings.pointerAccelProfile,
                        compositorSettings.naturalScroll,
                        val
                    )
                }
            }
        }

        SectionHeader {
            title: qsTr("Teclado")
            subtitle: qsTr("Mapa XKB, variante e repetição automática de teclas.")
        }

        SettingsCard {
            ComboRow {
                title: qsTr("Layout do teclado")
                model: root.keyboardLayouts
                textRole: "label"
                controlEnabled: compositorSettings.connected
                currentIndex: root.indexInList(root.keyboardLayouts, compositorSettings.keyboardLayout)
                onActivated: function(idx) {
                    compositorSettings.setKeyboardConfig(
                        root.keyboardLayouts[idx].id,
                        compositorSettings.keyboardVariant,
                        compositorSettings.repeatRate,
                        compositorSettings.repeatDelay
                    )
                }
            }

            ComboRow {
                title: qsTr("Variante")
                model: root.keyboardVariants
                textRole: "label"
                controlEnabled: compositorSettings.connected
                currentIndex: root.indexInList(root.keyboardVariants, compositorSettings.keyboardVariant)
                onActivated: function(idx) {
                    compositorSettings.setKeyboardConfig(
                        compositorSettings.keyboardLayout,
                        root.keyboardVariants[idx].id,
                        compositorSettings.repeatRate,
                        compositorSettings.repeatDelay
                    )
                }
            }

            SliderRow {
                title: qsTr("Velocidade de repetição")
                description: qsTr("Caracteres por segundo ao manter uma tecla pressionada")
                from: 10
                to: 80
                stepSize: 5
                suffix: qsTr(" /s")
                controlEnabled: compositorSettings.connected
                value: compositorSettings.repeatRate
                onMoved: function(val) {
                    compositorSettings.setKeyboardConfig(
                        compositorSettings.keyboardLayout,
                        compositorSettings.keyboardVariant,
                        Math.round(val),
                        compositorSettings.repeatDelay
                    )
                }
            }

            SliderRow {
                title: qsTr("Atraso antes de repetir")
                description: qsTr("Tempo em milissegundos antes de iniciar a repetição")
                showDivider: false
                from: 150
                to: 1000
                stepSize: 50
                suffix: " ms"
                controlEnabled: compositorSettings.connected
                value: compositorSettings.repeatDelay
                onMoved: function(val) {
                    compositorSettings.setKeyboardConfig(
                        compositorSettings.keyboardLayout,
                        compositorSettings.keyboardVariant,
                        compositorSettings.repeatRate,
                        Math.round(val)
                    )
                }
            }
        }

        SectionHeader {
            title: qsTr("Teste de Digitação")
            subtitle: qsTr("Experimente acentos, cedilha e repetição imediatamente abaixo.")
        }

        SettingsCard {
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spaceSm

                TextField {
                    id: testTypingField
                    Layout.fillWidth: true
                    implicitHeight: 36
                    placeholderText: qsTr("Digite aqui para testar layout e repetição…")
                    placeholderTextColor: Theme.textMuted
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBody
                    selectByMouse: true
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: Theme.controlBg
                        border.width: 1
                        border.color: testTypingField.activeFocus ? Theme.accent : Theme.controlBorder
                    }
                }

                Button {
                    id: clearTypingBtn
                    text: qsTr("Limpar")
                    enabled: testTypingField.text.length > 0
                    onClicked: testTypingField.text = ""
                    background: Rectangle {
                        radius: Theme.radiusSm
                        color: clearTypingBtn.hovered ? Theme.controlHoverBg : Theme.controlBg
                        border.width: 1
                        border.color: Theme.controlBorder
                        opacity: clearTypingBtn.enabled ? 1.0 : 0.45
                    }
                    contentItem: Text {
                        text: clearTypingBtn.text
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
    }
}
