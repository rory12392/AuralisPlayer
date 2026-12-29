import QtQuick
import QtTest
import Auralis.Ui

// 輸出面板的版面（S-14，US-37 AC-37-2、AC-37-9，T-239）：模組區塊很多、裝置名稱很長、視窗 960×640 時
// 面板不超出視窗、內容可以捲動、用 Tab 走到的每個控制項都完整露出；裝置列的文字不重疊；數值是等寬字。
// 區塊登記後收不回來，所以和 tst_output 分開一個檔（各自一個行程）。
Item {
    id: root
    width: 960
    height: 640

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
        playbarSource: "qrc:/qt/qml/Auralis/Ui/shell/Playbar.qml"
    }

    TestCase {
        name: "OutputPanelLayout"
        when: windowShown

        // 浮層裡由 Repeater 產生的列 findChild 找不到，從面板的內容往下找
        function searchItems(parent, name) {
            for (const child of Array.from(parent.children)) {
                const found = child.objectName === name ? child : searchItems(child, name)
                if (found)
                    return found
            }
            return null
        }
        function item(name) {
            const panel = findChild(shell, "outputPanel")
            const found = (panel && searchItems(panel, name)) || findChild(shell, name)
            verify(found !== null, name)
            return found
        }

        function initTestCase() {
            nowPlayingProbe.addFixture("outputPanel", "test/panel", "OutputPanelSectionFixture.qml", 10)
        }

        function init() {
            fakeOutputs.reset()
            fakeOutputs.setLongDevices()
            fakePlayback.setOutput("WASAPI 獨占", ["等化器", "升頻 44.1 → 705.6 kHz", "音量 85%"], "")
            fakePlayback.setOutputRates(44100, 16, 705600, 32)
            shell.forceActiveFocus()
            keyClick(Qt.Key_O, Qt.ControlModifier)
            tryVerify(() => item("outputPanel").visible && Output.devices.length === 8)
            tryVerify(() => item("panelFixtureBox5").height > 0)
        }

        function cleanup() {
            Output.panelOpen = false
            fakeOutputs.reset()
        }

        function inWindow(scope) {
            return scope.mapToItem(shell, 0, 0).y >= 0
                    && scope.mapToItem(shell, 0, scope.height).y <= root.height
        }

        // 完整露在 view（捲動區）裡
        function shownIn(target, view) {
            const top = target.mapToItem(view, 0, 0).y
            return top >= -0.5 && top + target.height <= view.height + 0.5
        }

        // Tab 走過面板裡的每個控制項：都在捲動區裡看得到，最後到得了「輸出進階設定」；再往回也看得到
        function test_every_control_reachable() {
            const scope = item("outputPanel")
            tryVerify(() => inWindow(scope), 5000,
                      "面板在視窗內：" + scope.mapToItem(shell, 0, scope.height).y)
            const view = item("outputPanelContent")
            verify(view.contentHeight > view.height, "內容放不下、要捲動")
            const wanted = ["panelFixtureBox0", "panelFixtureBox5", "outputAdvanced"]
            const reached = []
            for (let i = 0; i < 30 && reached.indexOf("outputAdvanced") < 0; ++i) {
                keyClick(Qt.Key_Tab)
                const focused = shell.Window.activeFocusItem
                reached.push(focused.objectName)
                if (focused.objectName.startsWith("outputRow"))
                    continue
                tryVerify(() => shownIn(focused, view), 5000, "看得到 " + focused.objectName)
            }
            for (const name of wanted)
                verify(reached.indexOf(name) >= 0, "Tab 到得了 " + name)
            for (let i = 0; i < 7; ++i)
                keyClick(Qt.Key_Tab, Qt.ShiftModifier)
            const back = shell.Window.activeFocusItem
            verify(back.objectName !== "outputAdvanced")
            tryVerify(() => shownIn(back, back.objectName.startsWith("outputRow") ? item("outputDeviceList") : view),
                      5000, "往回看得到 " + back.objectName)
            // 關掉再開：焦點留在上次的控制項（原本的行為），也看得到
            const last = item("outputAdvanced")
            last.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Escape)
            keyClick(Qt.Key_O, Qt.ControlModifier)
            tryVerify(() => last.activeFocus && view.contentY > 0 && shownIn(last, view))
            // 焦點在裝置列、捲走之後再開：從最上面開始
            item("outputRow0").forceActiveFocus(Qt.TabFocusReason)
            tryCompare(view, "contentY", 0)
            view.contentY = view.contentHeight - view.height
            keyClick(Qt.Key_Escape)
            keyClick(Qt.Key_O, Qt.ControlModifier)
            tryVerify(() => shell.Window.activeFocusItem.objectName === "outputRow0")
            wait(100)
            compare(view.contentY, 0)
        }

        // 視窗夠高時不用捲
        function test_tall_window_does_not_scroll() {
            root.height = 1200
            try {
                const view = item("outputPanelContent")
                tryVerify(() => view.height >= view.contentHeight - 0.5, 5000,
                          view.height + " / " + view.contentHeight)
                verify(inWindow(item("outputPanel")))
            } finally {
                root.height = 640
            }
        }

        // 長裝置名稱：路徑、名稱、右側說明三段不重疊、都在列內
        function test_long_device_names_do_not_overlap() {
            for (let i = 0; i < Output.devices.length; ++i) {
                const parts = item("outputRow" + i).contentItem.children
                compare(parts.length, 3)
                verify(parts[0].x + parts[0].width <= parts[1].x, "路徑和名稱，第 " + i + " 列")
                verify(parts[1].x + parts[1].width <= parts[2].x, "名稱和說明，第 " + i + " 列")
                verify(parts[1].truncated, "名稱截斷，第 " + i + " 列")
            }
            // 上排的輸出按鈕：名稱和狀態標籤不重疊
            root.width = 1440
            try {
                const path = item("outputPathText")
                const tag = item("outputStatusTag")
                keyClick(Qt.Key_1)
                tryVerify(() => path.visible)
                verify(path.mapToItem(tag, path.width, 0).x <= 0, "輸出按鈕的名稱在標籤左邊")
            } finally {
                root.width = 960
            }
        }

        // 訊號路徑的三個數值都是等寬小字
        function test_values_are_monospaced() {
            for (const name of ["signalPathSourceText", "signalPathProcessingText", "signalPathDacText"]) {
                compare(item(name).font.family, Theme.monoSmall.family)
                compare(item(name).font.pixelSize, Theme.textSmall)
            }
            compare(item("signalPathDacText").text, "705.6 kHz / 32 bit")
        }
    }
}
