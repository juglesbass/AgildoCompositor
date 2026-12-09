import QtQuick
import QtQuick.Controls

SettingsRow {
    id: root

    property var model: []
    property int currentIndex: 0
    property string textRole: ""
    property bool controlEnabled: true
    signal activated(int index)

    ComboBox {
        id: combo
        implicitWidth: 190
        implicitHeight: 30
        model: root.model
        currentIndex: root.currentIndex
        textRole: root.textRole
        enabled: root.controlEnabled
        onActivated: function(index) {
            root.activated(index)
        }

        contentItem: Text {
            leftPadding: 10
            rightPadding: 26
            text: combo.displayText
            color: Theme.textPrimary
            font.pixelSize: Theme.fontBody
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            radius: Theme.radiusSm
            color: combo.hovered ? Theme.controlHoverBg : Theme.controlBg
            border.width: 1
            border.color: combo.activeFocus ? Theme.accent : Theme.controlBorder
        }

        indicator: Text {
            x: combo.width - width - 8
            y: combo.topPadding + (combo.availableHeight - height) / 2
            text: "▾"
            color: Theme.textSecondary
            font.pixelSize: 12
        }

        popup: Popup {
            y: combo.height + 4
            width: combo.width
            padding: 4

            background: Rectangle {
                radius: Theme.radiusMd
                color: Theme.cardBg
                border.width: 1
                border.color: Theme.cardBorder
            }

            contentItem: ListView {
                clip: true
                implicitHeight: Math.min(contentHeight, 240)
                model: combo.popup.visible ? combo.delegateModel : null
                currentIndex: combo.highlightedIndex
            }
        }

        delegate: ItemDelegate {
            width: combo.width - 8
            height: 28
            highlighted: combo.highlightedIndex === index

            background: Rectangle {
                radius: Theme.radiusSm
                color: parent.highlighted ? Theme.accent : "transparent"
            }

            contentItem: Text {
                text: root.textRole.length > 0 && typeof modelData === "object" && modelData !== null
                      ? modelData[root.textRole]
                      : String(modelData)
                color: parent.highlighted ? Theme.accentText : Theme.textPrimary
                font.pixelSize: Theme.fontBody
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
        }
    }
}
