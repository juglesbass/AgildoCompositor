import QtQuick
import QtQuick.Layouts

SettingsRow {
    id: root

    property var options: []
    property int currentIndex: 0
    property bool controlEnabled: true
    signal selected(int index)

    Rectangle {
        radius: Theme.radiusMd
        color: Theme.controlBg
        border.width: 1
        border.color: Theme.controlBorder
        implicitHeight: 30
        implicitWidth: segRow.implicitWidth + 6
        opacity: root.controlEnabled ? 1.0 : 0.45

        Row {
            id: segRow
            anchors.centerIn: parent
            spacing: 2

            Repeater {
                model: root.options

                delegate: Rectangle {
                    required property int index
                    required property var modelData

                    readonly property bool isSelected: index === root.currentIndex
                    radius: Theme.radiusSm
                    height: 24
                    width: Math.max(76, segLabel.implicitWidth + 20)
                    color: isSelected
                           ? Theme.accent
                           : (segMouse.containsMouse ? Theme.controlHoverBg : "transparent")

                    Behavior on color {
                        ColorAnimation { duration: Theme.animFast }
                    }

                    Text {
                        id: segLabel
                        anchors.centerIn: parent
                        text: String(modelData)
                        color: isSelected ? Theme.accentText : Theme.textPrimary
                        font.pixelSize: Theme.fontHint
                        font.weight: isSelected ? Font.DemiBold : Font.Normal
                    }

                    MouseArea {
                        id: segMouse
                        anchors.fill: parent
                        enabled: root.controlEnabled
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.selected(index)
                    }
                }
            }
        }
    }
}
