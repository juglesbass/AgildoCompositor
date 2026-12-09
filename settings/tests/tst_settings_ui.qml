import QtQuick
import QtTest
import AgildoSettings

Item {
    id: testRoot
    width: 960
    height: 680

    Loader {
        id: mainLoader
        active: false
        source: "qrc:/qt/qml/AgildoSettings/Main.qml"
    }

    ConfirmCountdownDialog {
        id: countdownDlg
    }

    ToggleRow {
        id: toggleSample
        title: "Teste"
        checked: false
        property bool seenToggle: false
        onToggled: function(val) {
            checked = val
            seenToggle = true
        }
    }

    SignalSpy {
        id: confirmSpy
        target: countdownDlg
        signalName: "confirmed"
    }

    SignalSpy {
        id: revertSpy
        target: countdownDlg
        signalName: "reverted"
    }

    TestCase {
        name: "AgildoSettingsUi"
        when: windowShown

        function test_01_navigation_and_search() {
            mainLoader.active = true
            tryCompare(mainLoader, "status", Loader.Ready, 3000)
            const mainWin = mainLoader.item
            verify(mainWin !== null)
            compare(mainWin.activePageId, "appearance")

            const pages = ["displays", "input", "effects", "system", "about", "appearance"]
            for (let i = 0; i < pages.length; ++i) {
                mainWin.navigateToPage(pages[i])
                compare(mainWin.activePageId, pages[i])
            }

            mainWin.searchQuery = "steam"
            compare(mainWin.filteredPages.length, 1)
            compare(mainWin.filteredPages[0].id, "displays")

            mainWin.searchQuery = "zzzinexistente"
            compare(mainWin.filteredPages.length, 0)

            mainWin.searchQuery = ""
            compare(mainWin.filteredPages.length, 6)

            mainWin.close()
        }

        function test_02_reduce_motion_and_theme() {
            systemInfo.reduceMotion = true
            tryCompare(Theme, "reduceMotion", true, 1000)
            compare(Theme.animShort, 0)
            compare(Theme.animFast, 0)

            systemInfo.reduceMotion = false
            tryCompare(Theme, "reduceMotion", false, 1000)
            verify(Theme.animShort > 0)

            systemInfo.themeMode = 2 // claro
            tryCompare(Theme, "dark", false, 1000)
            systemInfo.themeMode = 1 // escuro
            tryCompare(Theme, "dark", true, 1000)
        }

        function test_03_compositor_and_xwayland_rules() {
            compositorSettings.setOutputScale(225)
            compare(compositorSettings.scalePercent, 225)

            const beforeCount = compositorSettings.xwaylandScaleRules.length
            compositorSettings.setXwaylandScaleRule(0, "steam_app_*", 100)
            compare(compositorSettings.xwaylandScaleRules.length, beforeCount + 1)

            compositorSettings.removeXwaylandScaleRule(0, "steam_app_*")
            compare(compositorSettings.xwaylandScaleRules.length, beforeCount)

            compositorSettings.setConnectedState(false)
            compare(compositorSettings.connected, false)
            compositorSettings.reconnect()
            compare(compositorSettings.connected, true)
        }

        function test_04_countdown_dialog_and_components() {
            confirmSpy.clear()
            revertSpy.clear()

            countdownDlg.openCountdown("Teste", "Mensagem", 15)
            compare(countdownDlg.remainingSeconds, 15)
            countdownDlg.acceptChanges()
            compare(confirmSpy.count, 1)

            countdownDlg.openCountdown("Teste", "Mensagem", 10)
            countdownDlg.revertChanges()
            compare(revertSpy.count, 1)

            toggleSample.toggled(true)
            verify(toggleSample.seenToggle)
            compare(toggleSample.checked, true)
        }
    }
}
