import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: root

    property int defaultSeconds: 15
    property int remainingSeconds: 15
    property string dialogTitle: qsTr("Confirmar alterações de tela")
    property string dialogMessage: qsTr("Deseja manter a nova configuração antes que seja revertida automaticamente?")

    signal confirmed()
    signal reverted()

    modal: true
    anchors.centerIn: Overlay.overlay
    width: 420
    closePolicy: Popup.NoAutoClose

    function openCountdown(titleText, messageText, seconds) {
        if (titleText && titleText.length > 0) {
            dialogTitle = titleText
        }
        if (messageText && messageText.length > 0) {
            dialogMessage = messageText
        }
        defaultSeconds = (seconds && seconds > 0) ? seconds : 15
        remainingSeconds = defaultSeconds
        countdownTimer.restart()
        open()
    }

    function acceptChanges() {
        countdownTimer.stop()
        close()
        confirmed()
    }

    function revertChanges() {
        countdownTimer.stop()
        close()
        reverted()
    }

    Timer {
        id: countdownTimer
        interval: 1000
        repeat: true
        running: false
        onTriggered: {
            if (root.remainingSeconds <= 1) {
                root.revertChanges()
            } else {
                root.remainingSeconds -= 1
            }
        }
    }

    background: Rectangle {
        radius: Theme.radiusCard
        color: Theme.cardBg
        border.width: 1
        border.color: Theme.cardBorder
    }

    contentItem: ColumnLayout {
        spacing: Theme.spaceMd

        Text {
            text: root.dialogTitle
            color: Theme.textPrimary
            font.pixelSize: 16
            font.weight: Font.DemiBold
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        Text {
            text: root.dialogMessage
            color: Theme.textSecondary
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        Text {
            text: qsTr("Revertendo automaticamente em %1 s…").arg(root.remainingSeconds)
            color: Theme.warning
            font.pixelSize: Theme.fontHint
            font.weight: Font.Medium
            Layout.fillWidth: true
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 4
            radius: 2
            color: Theme.controlBg

            Rectangle {
                height: parent.height
                radius: 2
                color: Theme.accent
                width: root.defaultSeconds > 0
                       ? parent.width * (root.remainingSeconds / root.defaultSeconds)
                       : 0

                Behavior on width {
                    NumberAnimation { duration: Theme.reduceMotion ? 0 : 250 }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spaceSm
            spacing: Theme.spaceSm

            Item { Layout.fillWidth: true }

            Button {
                id: revertBtn
                text: qsTr("Reverter agora")
                onClicked: root.revertChanges()

                background: Rectangle {
                    radius: Theme.radiusSm
                    color: revertBtn.hovered ? Theme.controlHoverBg : Theme.controlBg
                    border.width: 1
                    border.color: Theme.controlBorder
                }
                contentItem: Text {
                    text: revertBtn.text
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBody
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: 12
                    rightPadding: 12
                    topPadding: 6
                    bottomPadding: 6
                }
            }

            Button {
                id: keepBtn
                text: qsTr("Manter alterações")
                onClicked: root.acceptChanges()

                background: Rectangle {
                    radius: Theme.radiusSm
                    color: Theme.accent
                    opacity: keepBtn.hovered ? 0.9 : 1.0
                }
                contentItem: Text {
                    text: keepBtn.text
                    color: Theme.accentText
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: 12
                    rightPadding: 12
                    topPadding: 6
                    bottomPadding: 6
                }
            }
        }
    }
}
