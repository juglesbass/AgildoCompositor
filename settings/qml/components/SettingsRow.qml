import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: root

    property string title: ""
    property string description: ""
    property bool showDivider: true
    default property alias control: controlSlot.data

    Layout.fillWidth: true
    spacing: Theme.spaceMd

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spaceLg

        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: 2

            Text {
                text: root.title
                color: Theme.textPrimary
                font.pixelSize: Theme.fontBody
                font.weight: Font.Medium
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            Text {
                visible: root.description.length > 0
                text: root.description
                color: Theme.textSecondary
                font.pixelSize: Theme.fontHint
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }

        RowLayout {
            id: controlSlot
            Layout.alignment: Qt.AlignVCenter | Qt.AlignRight
            spacing: Theme.spaceSm
        }
    }

    Rectangle {
        visible: root.showDivider
        Layout.fillWidth: true
        Layout.preferredHeight: 1
        color: Theme.divider
    }
}
