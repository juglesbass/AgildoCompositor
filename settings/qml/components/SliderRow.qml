import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

SettingsRow {
    id: root

    property real value: 0
    property real from: 0
    property real to: 100
    property real stepSize: 1
    property string suffix: ""
    property int decimals: 0
    property bool controlEnabled: true
    signal moved(real value)

    RowLayout {
        spacing: Theme.spaceMd

        Slider {
            id: slider
            implicitWidth: 180
            from: root.from
            to: root.to
            stepSize: root.stepSize
            value: root.value
            enabled: root.controlEnabled
            onMoved: root.moved(value)

            background: Rectangle {
                x: slider.leftPadding
                y: slider.topPadding + slider.availableHeight / 2 - height / 2
                implicitWidth: 180
                implicitHeight: 4
                width: slider.availableWidth
                height: implicitHeight
                radius: 2
                color: Theme.controlBg

                Rectangle {
                    width: slider.visualPosition * parent.width
                    height: parent.height
                    radius: 2
                    color: Theme.accent
                }
            }

            handle: Rectangle {
                x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
                y: slider.topPadding + slider.availableHeight / 2 - height / 2
                implicitWidth: 16
                implicitHeight: 16
                radius: 8
                color: "#FFFFFF"
                border.width: 1
                border.color: slider.pressed ? Theme.accent : Theme.controlBorder
            }
        }

        Text {
            Layout.minimumWidth: 52
            horizontalAlignment: Text.AlignRight
            text: Number(slider.value).toFixed(root.decimals) + root.suffix
            color: Theme.textSecondary
            font.pixelSize: Theme.fontHint
            font.weight: Font.Medium
        }
    }
}
