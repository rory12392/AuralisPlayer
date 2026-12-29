import QtQuick
import QtTest
import Auralis.Ui

// 輸出按鈕（S-02）與輸出面板（S-14）：在真的主視窗殼裡用鍵盤走 Ctrl+O 開關、數字鍵與方向鍵選裝置、
// Esc 關閉後焦點回到輸出按鈕；被佔用的裝置不切換並寫原因；輸出狀態與裝置錯誤的顯示（AC-02-3、4、6）。
// Output 背後是假的 PlaybackService（fakePlayback）與假的輸出清單（fakeOutputs）。
Item {
    id: root
    width: 1440
    height: 900

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
        playbarSource: "qrc:/qt/qml/Auralis/Ui/shell/Playbar.qml"
    }

    TestCase {
        name: "Output"
        when: windowShown

        function item(name) {
            const found = findChild(shell, name)
            verify(found !== null, name)
            return found
        }

        function selectedRow() {
            return Output.devices.findIndex(row => row.selected)
        }

        // 輸出按鈕的下緣：面板從這裡往下開（T-231）
        function buttonBottom() {
            const button = item("outputButton")
            return button.mapToItem(shell, 0, button.height).y
        }

        function panelInWindow(scope) {
            return scope.mapToItem(shell, 0, 0).y >= 0
                    && scope.mapToItem(shell, 0, scope.height).y <= root.height
        }

        function init() {
            Output.panelOpen = false
            fakeOutputs.reset()
            fakePlayback.setOutput("", [], "")
            shell.forceActiveFocus()
        }

        function test_status_on_button() {
            const tag = item("outputStatusTag")
            compare(tag.variant, "idle")
            fakePlayback.setOutput("WASAPI 獨占", [], "")
            compare(tag.text, "位元完美")
            compare(tag.variant, "amber")
            compare(item("outputFormatText").text, "96 kHz / 24 bit")
            fakePlayback.setOutput("WASAPI 共享", ["共享模式"], "")
            compare(tag.text, "共享模式")
            compare(tag.variant, "neutral")
            // 裝置錯誤：signal 標籤寫原因，通知列帶「重試」
            fakePlayback.setOutput("", [], "裝置被其他程式使用中")
            compare(tag.text, "裝置被其他程式使用中")
            compare(tag.variant, "signal")
            compare(Notifier.current.actionText, "重試")
            verify(Notifier.current.text.indexOf("裝置被其他程式使用中") >= 0)
            Notifier.dismiss(Notifier.current.id)
        }

        // 窄視窗（< 1200）只留取樣率；沒有播放、沒有取樣率時留輸出路徑，按鈕不是空的（T-231）
        function test_narrow_button_never_empty() {
            const path = item("outputPathText")
            const format = item("outputFormatText")
            root.width = 960
            try {
                tryCompare(item("outputButton"), "compact", true)
                verify(path.visible && !format.visible)
                verify(path.text.length > 0)
                compare(path.text, Output.pathName)
                fakePlayback.setOutput("WASAPI 獨占", [], "")
                verify(format.visible && !path.visible)
            } finally {
                root.width = 1440
            }
        }

        // P-117（T-202）：原因很長（6 項）時狀態標籤在按鈕內截斷（省略號），不超出按鈕左緣、不蓋到第二行；
        // 完整原因照舊在按鈕的可讀名稱，並出現在 ToolTip（「、」分隔，和 reasons 同順序）。深色 1600 寬存一張截圖
        function test_long_status_tag_stays_in_button() {
            const originalMode = ThemeController.mode
            root.width = 1600
            root.height = 900
            ThemeController.overrideMode("void")
            try {
                const reasons = ["ReplayGain −6.2 dB", "等化器", "升頻 44.1 → 705.6 kHz",
                                 "音量 85%", "浮點轉成 32 bit 整數", "共享模式"]
                fakePlayback.setOutput("WASAPI 共享", reasons, "")
                fakePlayback.setOutputRates(44100, 16, 705600, 32)
                const button = item("outputButton")
                const tag = item("outputStatusTag")
                const format = item("outputFormatText")
                const full = reasons.join("、")
                tryCompare(Output, "statusText", full)
                // 等標籤換上新的（長的）文字、排好版
                tryVerify(() => tag.text.startsWith("ReplayGain") && tag.width > 100, 5000,
                          "標籤換上長原因：" + tag.text)
                const left = tag.mapToItem(button, 0, 0).x
                verify(left >= button.leftPadding - 0.5, "標籤左緣在按鈕內：" + left)
                verify(left + tag.width <= button.width - button.rightPadding + 0.5,
                       "標籤右緣在按鈕內：" + (left + tag.width) + " / " + button.width)
                verify(tag.text !== full && tag.text.endsWith("…"), "標籤截斷：" + tag.text)
                // 第二行（取樣率／位元深度）完整、不被標籤蓋到
                verify(format.implicitWidth <= format.width + 0.5,
                       "取樣率那行完整：" + format.implicitWidth + " / " + format.width)
                verify(format.mapToItem(button, 0, 0).x + format.width <= left + 0.5,
                       "取樣率那行在標籤左邊")
                verify(button.Accessible.name.indexOf(full) >= 0, "可讀名稱有完整原因")
                wait(200)
                grabImage(root).save(testTmpDir + "/t-202-playbar-long-status-void-1600.png")
                // 截斷時鍵盤焦點（或滑鼠移上去）出現 ToolTip，內容是完整原因
                const tip = item("outputToolTip")
                compare(tip.text, full)
                button.forceActiveFocus(Qt.TabFocusReason)
                tryCompare(tip, "opened", true)
                verify(tip.width > 0)
                // 短的原因不截斷、不出 ToolTip
                fakePlayback.setOutput("WASAPI 共享", ["共享模式"], "")
                tryCompare(tag, "text", "共享模式")
                tryCompare(tip, "visible", false)
                shell.forceActiveFocus()
            } finally {
                ThemeController.overrideMode(originalMode)
                root.width = 1440
                root.height = 900
            }
        }

        function test_keyboard() {
            keyClick(Qt.Key_O, Qt.ControlModifier)
            verify(Output.panelOpen)
            const panel = item("outputPanel")
            tryVerify(() => panel.visible)
            compare(Output.devices.length, 3)
            // 數字鍵直接選第 n 列
            keyClick(Qt.Key_3)
            compare(fakeOutputs.selected().slice(-1)[0], "sh1")
            compare(selectedRow(), 2)
            // 方向鍵在列之間移動並選取
            // 面板的列在 Popup 的浮層裡，從視窗的焦點元件確認
            tryVerify(() => shell.Window.activeFocusItem
                      && shell.Window.activeFocusItem.objectName === "outputRow2")
            keyClick(Qt.Key_Up)
            compare(fakeOutputs.selected().slice(-1)[0], "ex2")
            compare(selectedRow(), 1)
            // Esc 關閉，焦點回到輸出按鈕
            keyClick(Qt.Key_Escape)
            verify(!Output.panelOpen)
            tryVerify(() => item("outputButton").activeFocus)
            // 焦點在按鈕上時 Enter 打開、Ctrl+O 關閉
            keyClick(Qt.Key_Return)
            verify(Output.panelOpen)
            keyClick(Qt.Key_O, Qt.ControlModifier)
            verify(!Output.panelOpen)
        }

        function test_busy_device_keeps_output() {
            keyClick(Qt.Key_O, Qt.ControlModifier)
            keyClick(Qt.Key_1)
            compare(selectedRow(), 0)
            fakeOutputs.setBusy("ex2")
            keyClick(Qt.Key_2)
            compare(selectedRow(), 0)
            compare(Output.devices[1].note, "裝置被其他程式使用中")
            compare(Output.devices[1].noteTone, "signal")
            keyClick(Qt.Key_Escape)
        }

        function test_panel_fits_small_window() {
            // 視窗矮到放不下整個面板時（960×640 加上模組的區塊），裝置清單讓出高度、其餘捲動，
            // 面板底端仍在視窗內（面板從按鈕往下開）
            keyClick(Qt.Key_O, Qt.ControlModifier)
            const scope = item("outputPanel")
            tryVerify(() => scope.visible && scope.height > 0)
            const list = item("outputDeviceList")
            const full = list.height
            const row = full / Output.devices.length
            const others = scope.height - full
            const above = buttonBottom()
            keyClick(Qt.Key_Escape)
            root.height = Math.round(others + 2 * Theme.space2 + 2.5 * row + above)
            try {
                keyClick(Qt.Key_O, Qt.ControlModifier)
                tryVerify(() => scope.visible)
                tryVerify(() => list.height < full, 5000, "裝置清單讓出高度：" + list.height)
                verify(list.height >= 2 * Theme.space12, "至少留 2 列：" + list.height)
                tryVerify(() => panelInWindow(scope), 5000,
                          "面板底端在視窗內：" + scope.mapToItem(shell, 0, scope.height).y)
                keyClick(Qt.Key_Escape)
            } finally {
                root.height = 900
            }
        }

        function test_signal_path_long_processing_stays_in_panel_data() {
            return [
                {tag: "void-960", mode: "void", w: 960, h: 640},
                {tag: "paper-960", mode: "paper", w: 960, h: 640},
                {tag: "void-1600", mode: "void", w: 1600, h: 900},
                {tag: "paper-1600", mode: "paper", w: 1600, h: 900}
            ]
        }

        // 訊號路徑（S-14，T-194，P-115）：最長的說明（等化器＋升頻 705.6 kHz＋音量 85%）時整列不超出面板，
        // 「送到 DAC」完整在框內，「處理」換行；原因照處理順序。各尺寸與主題各存一張截圖
        function test_signal_path_long_processing_stays_in_panel(data) {
            const originalMode = ThemeController.mode
            root.width = data.w
            root.height = data.h
            ThemeController.overrideMode(data.mode)
            try {
                fakePlayback.setOutput("WASAPI 獨占",
                                       ["等化器", "升頻 44.1 → 705.6 kHz", "音量 85%"], "")
                fakePlayback.setOutputRates(44100, 16, 705600, 32)
                keyClick(Qt.Key_O, Qt.ControlModifier)
                const scope = item("outputPanel")
                tryVerify(() => scope.visible && scope.height > 0)
                const path = item("signalPath")
                const dac = item("signalPathDac")
                const text = item("signalPathProcessingText")
                compare(Output.processingText, "等化器、升頻 44.1 → 705.6 kHz、音量 85%")
                compare(Output.formatText, "705.6 kHz / 32 bit")
                tryVerify(() => path.width > 0 && path.width <= scope.width)
                const right = dac.mapToItem(scope, 0, 0).x + dac.width
                verify(right <= scope.width - Theme.space6 + 0.5,
                       "送到 DAC 在框內：" + right + " / " + scope.width)
                verify(text.paintedWidth <= text.width + 0.5, "處理的說明沒有超出自己那格")
                tryVerify(() => panelInWindow(scope), 5000, "面板在視窗內")
                wait(200)
                grabImage(root).save(testTmpDir + "/t-194-output-panel-" + data.tag + ".png")
                // 更長的說明（加 ReplayGain、外掛處理器與輸出端的原因）：「處理」換行、面板跟著長高，
                // 送到 DAC 仍在框內
                const shortHeight = scope.height
                fakePlayback.setOutput("WASAPI 共享",
                                       ["ReplayGain −6.2 dB", "等化器", "名稱很長的第三方外掛處理器（第一個）",
                                        "名稱很長的第三方外掛處理器（第二個）", "升頻 44.1 → 705.6 kHz",
                                        "音量 85%", "浮點轉成 32 bit 整數", "共享模式"], "")
                fakePlayback.setOutputRates(44100, 16, 705600, 32)
                tryVerify(() => text.lineCount >= 3, 5000, "處理換行：" + text.lineCount)
                wait(200)
                grabImage(root).save(testTmpDir + "/t-194-output-panel-" + data.tag + "-long.png")
                tryVerify(() => scope.height > shortHeight, 5000,
                          "面板長高：" + shortHeight + " → " + scope.height)
                verify(dac.mapToItem(scope, 0, 0).x + dac.width <= scope.width - Theme.space6 + 0.5,
                       "換行時送到 DAC 仍在框內")
                verify(text.mapToItem(scope, 0, 0).y + text.height <= scope.height,
                       "處理的最後一行在框內")
                tryVerify(() => panelInWindow(scope), 5000, "長高後面板仍在視窗內")
                keyClick(Qt.Key_Escape)
            } finally {
                ThemeController.overrideMode(originalMode)
                root.width = 1440
                root.height = 900
            }
        }

        function test_focused_row_revealed_after_list_resizes() {
            // 打開時清單還沒排好就捲過（例：還很矮時捲到焦點列），排好（高度改變）後焦點列要完整露出
            // 視窗矮到清單只放得下 2.5 列（3 列要捲動）
            keyClick(Qt.Key_O, Qt.ControlModifier)
            const scope = item("outputPanel")
            const list = item("outputDeviceList")
            tryVerify(() => scope.visible && list.height > 0)
            const row = list.height / Output.devices.length
            const others = scope.height - list.height
            const above = buttonBottom()
            keyClick(Qt.Key_Escape)
            root.height = Math.round(others + 2 * Theme.space2 + 2.5 * row + above)
            try {
                keyClick(Qt.Key_O, Qt.ControlModifier)
                tryVerify(() => scope.visible && list.height < list.contentHeight)
                keyClick(Qt.Key_1)
                tryVerify(() => shell.Window.activeFocusItem
                          && shell.Window.activeFocusItem.objectName === "outputRow0")
                // 焦點列（第一列）被捲掉一部分，之後清單高度又變了（排好）：焦點列要完整露出
                list.contentY = 10
                list.maxHeight = list.height - 1
                tryCompare(list, "contentY", 0)
                keyClick(Qt.Key_Escape)
            } finally {
                root.height = 900
            }
        }

        // 按 Tab 直到焦點元件符合 match（面板與設定頁的列都可能在浮層裡，從視窗的焦點元件確認）
        function tabUntil(match, what) {
            for (let i = 0; i < 30; ++i) {
                const focused = shell.Window.activeFocusItem
                if (focused && match(focused))
                    return focused
                keyClick(Qt.Key_Tab)
            }
            verify(false, "Tab 到得了 " + what)
        }

        function test_settings_output_section() {
            // 輸出面板的「輸出進階設定」開設定頁、停在「輸出」分區（US-02 設定頁的輸出裝置選擇）
            keyClick(Qt.Key_O, Qt.ControlModifier)
            tryVerify(() => item("outputPanel").visible)
            tabUntil(focused => focused.objectName === "outputAdvanced", "輸出進階設定")
            keyClick(Qt.Key_Return)
            tryVerify(() => !Output.panelOpen)
            compare(Navigator.currentPage, "settings")
            compare(Navigator.params.section, "output")
            tryVerify(() => findChild(shell, "settingsOutputRow2") !== null)
            const section = item("settingsOutput")
            const top = section.mapToItem(shell, 0, 0).y
            verify(top >= 0 && top < shell.height / 2, "輸出分區在畫面上方：" + top)

            // 狀態列的說明（記住的裝置不在時），使用者選了輸出後清掉
            Output.notice = "記住的輸出裝置「Spring 3」（WASAPI 獨占）不在，已改用預設裝置。"
            const notice = item("outputNotice")
            verify(notice.visible)
            compare(notice.text, Output.notice)

            // 鍵盤：Tab 到選取中的那列（還沒選過時是第一列），上下鍵換裝置與模式、立即生效
            tabUntil(focused => focused.objectName === "settingsOutputRow0", "輸出分區的裝置列")
            keyClick(Qt.Key_Down)
            compare(fakeOutputs.selected().slice(-1)[0], "ex2")
            compare(selectedRow(), 1)
            verify(!notice.visible)
            keyClick(Qt.Key_Down)
            compare(fakeOutputs.selected().slice(-1)[0], "sh1")
            compare(selectedRow(), 2)
            verify(item("settingsOutputRow2").checked)
            // 和輸出面板是同一份選擇
            keyClick(Qt.Key_O, Qt.ControlModifier)
            tryVerify(() => shell.Window.activeFocusItem
                      && shell.Window.activeFocusItem.objectName === "outputRow2")
            keyClick(Qt.Key_Escape)
        }

        function test_mouse_toggle() {
            const button = item("outputButton")
            mouseClick(button)
            verify(Output.panelOpen)
            // 再按一次按鈕本身是關閉，不是「點外面關閉後又打開」
            mouseClick(button)
            verify(!Output.panelOpen)
            mouseClick(button)
            verify(Output.panelOpen)
            // 點外面關閉
            mouseClick(root, 200, 200)
            tryVerify(() => !Output.panelOpen)
        }
    }
}
