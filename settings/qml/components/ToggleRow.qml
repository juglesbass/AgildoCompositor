import QtQuick
import QtQuick.Controls

SettingsRow {
    id: root

    property bool checked: false
    property bool controlEnabled: true
    signal toggled(bool checked)

    Switch {
        id: sw
        checked: root.checked
        enabled: root.controlEnabled
        onToggled: root.toggled(checked)

        indicator: Rectangle {
            implicitWidth: 40
            implicitHeight: 22
            x: sw.leftPadding
            y: parent.height / 2 - height / 2
            radius: 11
            color: sw.checked ? Theme.accent : Theme.controlBg
            border.width: 1
            border.color: sw.checked ? Theme.accent : Theme.controlBorder
            opacity: sw.enabled ? 1.0 : 0.45

            Behavior on color {
                ColorAnimation { duration: Theme.animShort }
            }

            Rectangle {
                width: 18
                height: 18
                radius: 9
                y: 1
                x: sw.checked ? parent.width - width - 2 : 2
                color: "#FFFFFF"
                border.width: 1
                border.color: Qt.rgba(0, 0, 0, 0.12)

                Behavior on x {
                    NumberAnimation { duration: Theme.animShort; easing.type: Easing.OutCubic }
                }
            }
        }
    }
}
