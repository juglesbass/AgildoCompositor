import QtQuick
import QtQuick.Layouts

Rectangle {
    id: root

    default property alias content: innerColumn.data
    property int innerPadding: Theme.spaceLg

    Layout.fillWidth: true
    implicitHeight: innerColumn.implicitHeight + innerPadding * 2
    radius: Theme.radiusCard
    color: Theme.cardBg
    border.width: 1
    border.color: Theme.cardBorder

    ColumnLayout {
        id: innerColumn
        anchors {
            left: parent.left
            right: parent.right
            top: parent.top
            margins: root.innerPadding
        }
        spacing: Theme.spaceMd
    }
}
