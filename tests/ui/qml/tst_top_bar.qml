import QtQuick
import QtTest
import Auralis.Ui

// 主視窗殼的新版面（T-231，AC-37-1、AC-37-9）：上排分頁的切換與鍵盤、模組登記與收回分頁；非音樂分頁收起
// 側欄與右面板、回來時還原原本的頁面、參數與面板狀態；在設定頁按 Ctrl+I、Ctrl+L、佇列與面板按鈕會回到
// 音樂並展開面板；輸出面板往下開、960×640 不超出視窗；掃描狀態只出現一處；整個殼的 Tab 順序。
// 設定頁照主程式登記成上排分頁（nowPlayingProbe.addTopTab），音樂庫的頁面照 LIB 的方式登記。
Item {
    id: root
    width: 1600
    height: 900

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
        playbarSource: "qrc:/qt/qml/Auralis/Ui/shell/Playbar.qml"
    }

    TestCase {
        name: "TopBar"
        when: windowShown

        function item(name) {
            const found = findChild(shell, name)
            verify(found !== null, name)
            return found
        }

        // 實際看得到（祖先都顯示）的那一個
        function shown(name) {
            const found = findChild(shell, name)
            return found !== null && found.visible
        }

        function rectOf(target) {
            const at = target.mapToItem(shell, 0, 0)
            return Qt.rect(at.x, at.y, target.width, target.height)
        }

        function panelIndex(id) {
            return UiRegistry.panels.findIndex(entry => entry.id === id)
        }

        function initTestCase() {
            nowPlayingProbe.registerLibraryPages()
            nowPlayingProbe.addFixture("panel", "panel/now-playing",
                                       "qrc:/qt/qml/Auralis/Ui/shell/NowPlayingPanel.qml", 10)
            nowPlayingProbe.addFixture("panel", "panel/lyrics", "SettingsSectionFixture.qml", 20)
        }

        function init() {
            root.width = 1600
            root.height = 900
            nowPlayingProbe.releaseTopTabs()
            nowPlayingProbe.addTopTab("settings", "設定", "qrc:/qt/qml/Auralis/Ui/shell/SettingsPage.qml", 30)
            fakePlayback.reset(3, 1)
            Output.panelOpen = false
            ShellState.panelOpen = true
            verify(Navigator.open("library", {tab: "artists"}))
            item("sidePanel").currentIndex = panelIndex("panel/now-playing")
            shell.forceActiveFocus()
            waitForPolish(shell.Window.window)
        }

        function test_layout() {
            const bar = rectOf(item("topBar"))
            compare(bar.x, 0)
            compare(bar.y, 0)
            compare(bar.width, root.width)
            compare(bar.height, Theme.headerHeight)
            // 側欄與面板在上排下面；輸出按鈕從播放列搬到上排最右邊
            compare(rectOf(item("sidebar")).y, Theme.headerHeight)
            compare(rectOf(item("sidePanel")).y, Theme.headerHeight)
            const output = rectOf(item("outputButton"))
            verify(output.y >= 0 && output.y + output.height <= Theme.headerHeight)
            verify(output.x >= root.width - Theme.panelWidth && output.x + output.width <= root.width)
            // 沒有自己工具列的頁面不留空列；有的在內容區最上面一列
            compare(rectOf(item("pageArea")).y, Theme.headerHeight + item("pageToolbarRow").height)
            verify(Navigator.open("test/toolbar-page"))
            tryVerify(() => shown("pageToolbarRow"))
            compare(rectOf(item("pageToolbarRow")).y, Theme.headerHeight)
            verify(item("pageToolbarRow").height >= Theme.controlHeight)
            verify(Navigator.open("dev/none") === false)
            verify(Navigator.open("settings"))
            tryVerify(() => !shown("pageToolbarRow"))
            tryVerify(() => rectOf(item("pageArea")).y === Theme.headerHeight)
        }

        // 上排的東西由左到右不重疊，960 寬也是；常駐項目放不下時縮窄
        function test_top_bar_no_overlap_data() {
            return [{tag: "960", w: 960}, {tag: "1200", w: 1200}, {tag: "1600", w: 1600}]
        }
        function test_top_bar_no_overlap(data) {
            root.width = data.w
            waitForPolish(shell.Window.window)
            const tabs = rectOf(item("topTabs"))
            const items = rectOf(item("toolbarItems"))
            const output = rectOf(item("outputButton"))
            verify(tabs.x >= Theme.sidebarWidth)
            verify(tabs.x + tabs.width <= items.x, "分頁和常駐項目重疊")
            verify(items.width > 0)
            tryVerify(() => rectOf(item("toolbarItems")).x + item("toolbarItems").width <= rectOf(item("outputButton")).x,
                      2000, "常駐項目和輸出按鈕重疊")
            verify(output.x + output.width <= root.width)
        }

        function test_switch_by_mouse_restores_music() {
            const music = item("topTab-music")
            const settings = item("topTab-settings")
            compare(music.text, "音樂")
            compare(settings.text, "設定")
            verify(music.current && !settings.current)
            mouseClick(settings)
            compare(Navigator.currentPage, "settings")
            verify(settings.current && !music.current)
            // 側欄與右面板收起、內容用整個寬度；使用者存的面板狀態不變
            verify(!shown("sidebar") && !shown("sidePanel"))
            verify(ShellState.panelOpen)
            tryVerify(() => rectOf(item("pageArea")).x === 0 && item("pageArea").width === root.width)
            // 回來：頁面、參數、面板與頁籤都照原樣
            mouseClick(music)
            compare(Navigator.currentPage, "library")
            compare(Navigator.params.tab, "artists")
            verify(shown("sidebar") && shown("sidePanel"))
            verify(ShellState.panelOpen)
            // 已經在音樂時再按不做事（返回還是回到設定，沒有多一筆歷史）
            mouseClick(music)
            compare(Navigator.currentPage, "library")
            verify(Navigator.back())
            compare(Navigator.currentPage, "settings")
        }

        function test_collapsed_panel_stays_collapsed() {
            ShellState.panelOpen = false
            mouseClick(item("topTab-settings"))
            verify(!ShellState.panelOpen)
            mouseClick(item("topTab-music"))
            verify(!ShellState.panelOpen)
            verify(shown("sidebar") && !shown("sidePanel"))
        }

        function test_switch_by_keyboard() {
            const music = item("topTab-music")
            const settings = item("topTab-settings")
            // Tab 只停在目前的分頁
            verify(music.activeFocusOnTab && !settings.activeFocusOnTab)
            music.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Left)
            compare(Navigator.currentPage, "library")
            keyClick(Qt.Key_Right)
            compare(Navigator.currentPage, "settings")
            verify(settings.activeFocus && settings.visualFocus)
            keyClick(Qt.Key_Right)
            compare(Navigator.currentPage, "settings")
            keyClick(Qt.Key_Left)
            compare(Navigator.currentPage, "library")
            compare(Navigator.params.tab, "artists")
            verify(music.activeFocus)
            compare(music.Accessible.role, Accessible.PageTab)
            compare(music.Accessible.name, "音樂")
        }

        // 模組登記、收回分頁時跟著變；目前那一頁的分頁被收回後，按「音樂」回得去
        function test_tabs_follow_registry() {
            compare(item("topTabs").count, 2)
            nowPlayingProbe.addTopTab("test/signal", "訊號", "ToolbarPageFixture.qml", 10)
            compare(item("topTabs").count, 3)
            // 依 order：音樂、訊號、設定（新的分頁在下一次排版才有位置）
            waitForPolish(shell.Window.window)
            verify(rectOf(item("topTab-music")).x < rectOf(item("topTab-test/signal")).x)
            tryVerify(() => rectOf(item("topTab-test/signal")).x < rectOf(item("topTab-settings")).x)
            mouseClick(item("topTab-test/signal"))
            compare(Navigator.currentTopTab, "test/signal")
            verify(!shown("sidebar"))
            nowPlayingProbe.releaseTopTabs()
            compare(item("topTabs").count, 1)
            compare(Navigator.currentTopTab, "")
            mouseClick(item("topTab-music"))
            compare(Navigator.currentPage, "library")
            compare(Navigator.params.tab, "artists")
        }

        function test_panel_actions_return_to_music_data() {
            return [
                {tag: "Ctrl+I", act: () => keyClick(Qt.Key_I, Qt.ControlModifier), panel: ""},
                {tag: "Ctrl+L", act: () => keyClick(Qt.Key_L, Qt.ControlModifier), panel: "panel/lyrics"},
                {tag: "佇列按鈕", act: () => mouseClick(item("queueButton")), panel: "panel/queue"},
                {tag: "面板按鈕", act: () => mouseClick(item("panelToggle")), panel: ""},
                {tag: "showPanel", act: () => Navigator.showPanel("panel/queue"), panel: "panel/queue"}
            ]
        }
        // 不論使用者存的是展開或收合，都要回到音樂並看得到面板
        function test_panel_actions_return_to_music(data) {
            for (const open of [true, false]) {
                verify(Navigator.open("library", {tab: "artists"}))
                ShellState.panelOpen = open
                verify(Navigator.open("settings"))
                verify(!item("panelToggle").checked)
                shell.forceActiveFocus()
                data.act()
                compare(Navigator.currentPage, "library")
                compare(Navigator.params.tab, "artists")
                verify(ShellState.panelOpen && shown("sidePanel"))
                verify(item("panelToggle").checked)
                if (data.panel.length > 0)
                    compare(item("sidePanel").currentIndex, panelIndex(data.panel))
            }
        }

        // 音樂分頁：面板開關照舊是切換；收合時播放列出現封面縮圖，非音樂分頁也有
        function test_panel_toggle_and_cover() {
            const toggle = item("panelToggle")
            verify(toggle.checked && !shown("playbarCover"))
            mouseClick(toggle)
            verify(!ShellState.panelOpen && !toggle.checked)
            verify(shown("playbarCover"))
            keyClick(Qt.Key_I, Qt.ControlModifier)
            verify(ShellState.panelOpen && toggle.checked)
            verify(Navigator.open("settings"))
            verify(shown("playbarCover"))
        }

        // 收起的側欄不能還留著鍵盤焦點（否則空白鍵會按到看不見的項目）
        function test_focus_leaves_hidden_sidebar() {
            const page = item("sidebarPage-library")
            page.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Comma, Qt.ControlModifier)
            compare(Navigator.currentPage, "settings")
            verify(!page.activeFocus)
            keyClick(Qt.Key_Space)
            compare(Navigator.currentPage, "settings")
        }

        function test_output_panel_opens_downward_data() {
            return [{tag: "960", w: 960, h: 640}, {tag: "1600", w: 1600, h: 900}]
        }
        function test_output_panel_opens_downward(data) {
            root.width = data.w
            root.height = data.h
            waitForPolish(shell.Window.window)
            keyClick(Qt.Key_O, Qt.ControlModifier)
            const scope = item("outputPanel")
            tryVerify(() => scope.visible && scope.height > 0)
            const button = rectOf(item("outputButton"))
            tryVerify(() => rectOf(scope).y >= button.y + button.height, 2000, "在按鈕下面")
            tryVerify(() => rectOf(scope).y + scope.height <= root.height, 2000, "下緣在視窗內")
            const panel = rectOf(scope)
            verify(Math.abs(panel.x + panel.width - button.x - button.width) < 1, "右緣對齊按鈕")
            verify(panel.x >= 0)
            keyClick(Qt.Key_Escape)
            verify(!Output.panelOpen)
            tryVerify(() => item("outputButton").activeFocus)
        }

        // 掃描中：音樂分頁在側欄、其他分頁在狀態列，同時只有一處；沒在掃描時都沒有
        function test_scan_status_in_one_place() {
            tryVerify(() => !Library.scanning, 10000)
            verify(!shown("sidebarScanStatus") && !shown("scanStatus"))
            verify(Library.addFolder(libraryProbe.makeFolder("shell-scan", 400, false)))
            verify(Library.scanning)
            verify(shown("sidebarScanStatus") && !shown("scanStatus"))
            const side = item("sidebarScanStatus")
            waitForPolish(shell.Window.window)
            verify(rectOf(side).x + side.width <= Theme.sidebarWidth, "掃描狀態超出側欄")
            verify(Navigator.open("settings"))
            verify(Library.scanning, "掃描太快結束，量不到")
            verify(!shown("sidebarScanStatus") && shown("scanStatus"))
            verify(Navigator.back())
            tryVerify(() => !Library.scanning, 30000)
            verify(!shown("sidebarScanStatus") && !shown("scanStatus"))
        }

        // Tab 順序：上排 → 側欄 → 頁面工具列 → 內容 → 面板 → 播放列；每一站都有焦點框
        function test_tab_order() {
            verify(Navigator.open("test/toolbar-page"))
            waitForPolish(shell.Window.window)
            const areas = ["topBar", "sidebar", "pageToolbarRow", "sidePanel", "playbar"]
            function areaOf(target) {
                for (let at = target; at; at = at.parent) {
                    if (areas.indexOf(at.objectName) >= 0)
                        return at.objectName
                }
                return ""
            }
            item("topTab-music").forceActiveFocus(Qt.TabFocusReason)
            const visited = []
            for (let i = 0; i < 80; ++i) {
                const focused = shell.Window.activeFocusItem
                const area = areaOf(focused)
                verify(focused.visible, "焦點在看不見的元件上")
                if (area.length > 0 && visited[visited.length - 1] !== area)
                    visited.push(area)
                if (focused.visualFocus !== undefined)
                    verify(focused.visualFocus, "沒有焦點框：" + focused)
                keyClick(Qt.Key_Tab)
                if (shell.Window.activeFocusItem === item("topTab-music"))
                    break
            }
            compare(visited.join(" "), areas.join(" "))
        }
    }
}
