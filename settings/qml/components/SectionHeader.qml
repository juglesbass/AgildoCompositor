import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: root

    property string title: ""
    property string subtitle: ""

    spacing: 2
    Layout.fillWidth: true

    Text {
        visible: root.title.length > 0
        text: root.title
        color: Theme.textPrimary
        font.pixelSize: Theme.fontSection
        font.weight: Font.DemiBold
        Layout.fillWidth: true
    }

    Text {
        visible: root.subtitle.length > 0
        text: root.subtitle
        color: Theme.textSecondary
        font.pixelSize: Theme.fontHint
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
}
