import QtQuick
import QtTest
import Auralis.Ui

// 設定頁的新版面（S-16，AC-37-1、AC-37-9，T-233）：分區清單、鍵盤切換、開頁參數、「現在的狀態」、
// 窄視窗、模組區塊壞掉、切走再回來的狀態。模組區塊是 quick_test_main 登記的一個正常、一個載不到的。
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
        name: "SettingsPage"
        when: windowShown

        readonly property var coreIds: ["library", "output", "playback", "plugins", "appearance", "about"]

        function item(name) {
            const found = findChild(shell, name)
            verify(found !== null, name)
            return found
        }
        function shown(name) {
            const found = findChild(shell, name)
            return found !== null && found.visible
        }
        function page() {
            return item("pageArea").item
        }
        function isInside(ancestor, child) {
            for (let it = child; it; it = it.parent) {
                if (it === ancestor)
                    return true
            }
            return false
        }
        function navIds() {
            return page().sections.map(s => s.id)
        }
        // 每次都從別的頁開，設定頁才是新載入的
        function openSettings(params) {
            verify(Navigator.open("library", {n: Date.now() + Math.random()}))
            verify(Navigator.open("settings", params ?? {}))
            tryVerify(() => findChild(shell, "settingsSectionList") !== null, 2000, "分區清單")
            waitForPolish(shell.Window.window)
        }
        // 用滑鼠在清單切過去，等內容排好
        function clickSection(id) {
            mouseClick(item("settingsNav-" + id))
            compare(page().currentSection, id)
            waitForPolish(shell.Window.window)
        }
        // 快照有沒有在被讀（每秒 4 次）
        function isWatched() {
            const before = fakePlayback.readCount()
            wait(600)
            return fakePlayback.readCount() > before
        }

        function initTestCase() {
            nowPlayingProbe.registerLibraryPages()
            // 和正式程式一樣是上排分頁：設定頁用整個寬度
            nowPlayingProbe.addTopTab("settings", "設定", "qrc:/qt/qml/Auralis/Ui/shell/SettingsPage.qml", 30)
        }
        function init() {
            root.width = 1600
            root.height = 900
            Output.panelOpen = false
            fakeOutputs.reset()
            fakePlayback.setOutput("", [], "")
            fakePlayback.setBuffers(-1, -1, false)
            pluginsProbe.reset()
        }
        function cleanup() {
            Navigator.open("library", {n: Date.now() + Math.random()})
        }

        function test_list_order_and_modules() {
            openSettings()
            compare(navIds(), ["library", "output", "playback", "test/ok", "test/broken", "plugins", "appearance", "about"])
            compare(page().sections.map(s => item("settingsNav-" + s.id).text),
                    ["音樂資料夾", "輸出", "播放", "測試模組", "壞掉的模組", "外掛", "外觀", "關於"])
            // 沒帶 section 時開第一區；一次只顯示一個分區
            compare(page().currentSection, "library")
            verify(item("settingsNav-library").current)
            verify(shown("settingsAddFolder"))
            verify(!shown("settingsOutput") && !shown("settingsPlugins") && !shown("themeControl"))
            // 模組收回登記：清單少掉那幾列，原本停在那一區時退到第一區
            mouseClick(item("settingsNav-test/ok"))
            compare(page().currentSection, "test/ok")
            page().moduleSections = []
            compare(navIds(), coreIds)
            compare(page().currentSection, "library")
        }

        function test_late_module_section() {
            // 開頁之後才登記的模組分區：指定的那一區出現後就切過去
            openSettings({section: "late"})
            compare(page().currentSection, "library")
            page().moduleSections = [{id: "late", title: "晚到的模組", order: 5,
                                      source: Qt.resolvedUrl("SettingsSectionFixture.qml")}]
            compare(navIds(), ["library", "output", "playback", "late", "plugins", "appearance", "about"])
            compare(page().currentSection, "late")
            tryVerify(() => shown("fixtureCheckbox"))
        }

        function test_keyboard() {
            openSettings()
            const first = item("settingsNav-library")
            for (let i = 0; i < 20 && !first.activeFocus; ++i)
                keyClick(Qt.Key_Tab)
            verify(first.activeFocus, "Tab 到得了分區清單")
            // 上下鍵移動並立即切換；到頂不動
            keyClick(Qt.Key_Up)
            compare(page().currentSection, "library")
            for (const id of navIds().slice(1)) {
                keyClick(Qt.Key_Down)
                compare(page().currentSection, id)
                verify(item("settingsNav-" + id).activeFocus)
                verify(item("settingsNav-" + id).visualFocus)
            }
            keyClick(Qt.Key_Down)
            compare(page().currentSection, "about")
            keyClick(Qt.Key_Up)
            compare(page().currentSection, "appearance")
            // Tab 進內容（清單只停一站），Shift+Tab 回到目前的分區
            keyClick(Qt.Key_Tab)
            verify(isInside(item("settingsContent"), shell.Window.activeFocusItem), "Tab 進到內容")
            keyClick(Qt.Key_Backtab)
            verify(item("settingsNav-appearance").activeFocus)
            // 用滑鼠點別列：焦點跟過去、不畫鍵盤焦點框，清單仍然只停一站
            clickSection("output")
            verify(item("settingsNav-output").activeFocus)
            verify(!item("settingsNav-output").visualFocus)
            compare(page().sections.filter(s => item("settingsNav-" + s.id).activeFocusOnTab).length, 1)
        }

        function test_section_params_data() {
            return [{tag: "library", mark: "settingsAddFolder"}, {tag: "output", mark: "settingsOutput"},
                    {tag: "playback", mark: "settingsPlayback"},
                    {tag: "plugins", mark: "settingsPlugins"}, {tag: "appearance", mark: "themeControl"},
                    {tag: "about", mark: "aboutAsioTrademark"}, {tag: "test/ok", mark: "fixtureCheckbox"}]
        }
        function test_section_params(data) {
            openSettings({section: data.tag})
            compare(page().currentSection, data.tag)
            tryVerify(() => shown(data.mark))
        }

        function test_unknown_section_and_report() {
            openSettings({section: "沒有這一區"})
            compare(page().currentSection, "library")
            openSettings({report: "open"})
            const dialog = item("scanReportDialog")
            tryVerify(() => dialog.opened)
            keyClick(Qt.Key_Escape)
            tryVerify(() => !dialog.visible)
        }

        function test_history() {
            openSettings()
            mouseClick(item("settingsNav-appearance"))
            compare(page().currentSection, "appearance")
            const same = page()
            // 已經在設定頁時從別處帶 section 開：切過去、頁面不重新載入、焦點不留在看不見的分區裡
            item("themeControl").forceActiveFocus(Qt.TabFocusReason)
            verify(Navigator.open("settings", {section: "plugins"}))
            compare(page(), same)
            compare(page().currentSection, "plugins")
            verify(item("settingsNav-plugins").activeFocus)
            // 登記處有變動時 Navigator 也會通知，不能把使用者換過的分區拉回來
            mouseClick(item("settingsNav-output"))
            nowPlayingProbe.addFixture("panel", "panel/x", "SettingsSectionFixture.qml", 90)
            compare(page().currentSection, "output")
            // 返回：先回到設定的前一筆（當時停在外觀），再返回就離開設定；換分區沒有留歷史
            verify(Navigator.back())
            compare(Navigator.currentPage, "settings")
            compare(page().currentSection, "appearance")
            verify(Navigator.back())
            compare(Navigator.currentPage, "library")
        }

        // 按「輸出進階設定」、自己換到別區、再按一次：要再切過去
        function test_link_works_twice() {
            openSettings()
            for (let i = 0; i < 2; ++i) {
                clickSection("about")
                Output.panelOpen = true
                tryVerify(() => shown("outputAdvanced"))
                waitForPolish(shell.Window.window)
                item("outputAdvanced").clicked()
                tryCompare(page(), "currentSection", "output")
                tryVerify(() => !Output.panelOpen)
                wait(5)
            }
        }

        function test_status_only_where_provided() {
            openSettings()
            verify(!shown("settingsStatusColumn"))
            const fullWidth = item("settingsContent").width
            verify(!isWatched(), "沒有右欄的分區不該讀快照")

            fakePlayback.setOutput("WASAPI 獨占", ["ReplayGain −6.2 dB"], "")
            fakePlayback.setBuffers(682.7, 10, false)
            clickSection("output")
            const column = item("settingsStatusColumn")
            verify(column.visible)
            compare(column.width, Theme.panelWidth)
            tryCompare(item("settingsContent"), "width", fullWidth - Theme.panelWidth)
            const values = () => [0, 1, 2, 3, 4, 5].map(i => findChild(findChild(column, "statusRow" + i), "statusValue").text)
            verify(isWatched(), "右欄看得到時要更新")
            compare(values(), ["WASAPI 獨占", "—", "96 kHz / 24 bit", "ReplayGain −6.2 dB", "實際 683 毫秒", "實際 10 毫秒"])
            // 裝置退回預設、不到 10 毫秒寫一位小數
            fakePlayback.setBuffers(1000, 2.67, true)
            tryVerify(() => values()[5] === "裝置不接受，改用裝置預設（實際 2.7 毫秒）")
            // 停止：不知道的寫「—」
            fakePlayback.setOutput("", [], "")
            fakePlayback.setBuffers(-1, -1, false)
            tryVerify(() => values()[5] === "—")
            compare(values().slice(2), ["—", "未在播放", "—", "—"])

            // 換到沒有狀態的分區、離開設定頁：沒有人看
            clickSection("about")
            verify(!column.visible)
            compare(column.width, 0)
            verify(!isWatched(), "換分區後不該再讀快照")
            clickSection("output")
            verify(isWatched())
            verify(Navigator.open("library", {n: "離開"}))
            verify(!isWatched(), "離開設定頁後不該再讀快照")
        }

        function test_status_stops_when_window_hidden() {
            openSettings({section: "output"})
            verify(isWatched())
            const window = shell.Window.window
            window.visible = false
            try {
                verify(!isWatched(), "視窗隱藏時不該讀快照")
            } finally {
                window.visible = true
            }
            tryVerify(() => isWatched())
        }

        function test_narrow_window_data() {
            return [{tag: "960×640", w: 960, h: 640}, {tag: "1200×800", w: 1200, h: 800}]
        }
        function test_narrow_window(data) {
            root.width = data.w
            root.height = data.h
            openSettings({section: "output"})
            tryVerify(() => findChild(shell, "settingsOutputRow2") !== null)
            const area = item("pageArea")
            const content = item("settingsContent")
            const inline = item("settingsStatusInline")
            verify(!item("settingsStatusColumn").visible)
            // 「現在的狀態」在分區內容下面，一樣在更新
            verify(inline.visible)
            const section = item("settingsOutput")
            verify(inline.mapToItem(area, 0, 0).y >= section.mapToItem(area, 0, section.height).y)
            verify(isWatched())
            for (const id of navIds()) {
                clickSection(id)
                const nav = item("settingsNav-" + id)
                verify(nav.mapToItem(area, 0, nav.height).y <= area.height, "清單在視窗內：" + id)
                compare(content.x, Theme.sidebarWidth)
                compare(content.x + content.width, area.width)
                verify(content.contentWidth <= content.width, "不能橫向捲動")
                const column = section.parent
                verify(column.x + column.width <= content.width && column.width <= 720)
                for (const child of column.children) {
                    if (child.visible)
                        verify(child.childrenRect.x + child.childrenRect.width <= column.width + 1, "超出內容欄：" + id)
                }
            }
        }

        function test_broken_module_section() {
            openSettings({section: "test/broken"})
            const broken = item("settingsSection-test/broken")
            const error = Array.from(broken.children).find(c => typeof c.retry === "function")
            verify(error !== undefined)
            tryVerify(() => error.visible)
            // 其他分區照常
            clickSection("test/ok")
            verify(shown("fixtureCheckbox"))
            verify(!broken.visible)
            clickSection("appearance")
            verify(shown("themeControl"))
        }

        function test_state_survives_switching() {
            openSettings()
            // 掃描中切走再回來：進度還在；掃完時顯示結果
            const path = libraryProbe.makeFolder("settings-switch", 400, false)
            verify(Library.addFolder(path))
            verify(Library.scanning)
            clickSection("test/ok")
            const box = item("fixtureCheckbox")
            mouseClick(box)
            verify(box.checked)
            clickSection("library")
            verify(Library.scanning, "掃描太快結束，量不到")
            verify(shown("settingsScanProgress"))
            clickSection("plugins")
            // 外掛操作的結果留著
            pluginsProbe.setPlugins([{ id: "AuralisAsio", name: "ASIO 輸出", type: "output", version: "0.1.0",
                                       state: "enabled", pending: "none" }])
            Plugins.setEnabled("AuralisAsio", false)
            const message = Plugins.message
            verify(message.length > 0)
            clickSection("test/ok")
            verify(item("fixtureCheckbox").checked)
            clickSection("plugins")
            verify(shown("pluginsMessage"))
            compare(item("pluginsMessage").text, message)
            tryVerify(() => !Library.scanning, 30000)
            clickSection("library")
            verify(shown("settingsReport"))
        }

        function test_asio_mark_in_each_section() {
            // 每個分區自己符合商標規則：外掛與關於一定有標示
            openSettings({section: "about"})
            verify(shown("aboutAsioTrademark"))
            clickSection("plugins")
            tryVerify(() => shown("pluginsAsio"))
            verify(Plugins.rows.find(r => r.asio).name.indexOf("ASIO®") === 0)
        }
    }
}
