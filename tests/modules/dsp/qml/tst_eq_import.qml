import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Dsp

// 設定頁「音訊處理」分區的「匯入預設組…」（S-16 第 3a 項，AC-21-4，T-135）：按鈕與說明、成功句、
// 正值前級增益的說明、略過的行（超過 10 列時固定 10 列高、內部捲動）、失敗句。
// 檔案用 tests/modules/dsp/fixtures/ 的小檔（只讀）；截圖給人看、不比對。
Item {
    id: root
    width: 1000
    height: 1400

    function find(item, name) {
        if (!item)
            return null
        if (item.objectName === name)
            return item
        const kids = item.children
        for (let i = 0; i < kids.length; ++i) {
            const found = find(kids[i], name)
            if (found)
                return found
        }
        return null
    }

    Rectangle {
        id: frame
        width: 680 + 2 * Theme.space6
        height: section.implicitHeight + 2 * Theme.space6
        color: Theme.bg

        DspSettingsSection {
            id: section
            x: Theme.space6
            y: Theme.space6
            width: 680
        }
    }

    TestCase {
        name: "EqImport"
        when: windowShown

        function grab(item, name) {
            let saved = false
            item.grabToImage(result => { saved = result.saveToFile(shotDir + "/" + name + ".png") })
            tryVerify(() => saved, 3000)
        }

        function cleanup() {
            EqImport.clear()
            for (let i = 0; i < 20 && Equalizer.presets.length > 1; ++i) {
                Equalizer.selectPreset(1)
                Equalizer.removePreset()
            }
            compare(Equalizer.presets.length, 1, "清不掉的預設組")
            Equalizer.enabled = false
            ThemeController.mode = "void"
        }

        function test_a_buttonAndDescription() {
            const button = find(section, "eqImportButton")
            verify(button.visible)
            compare(button.text, "匯入預設組…")
            verify(!find(section, "eqImportSuccess").visible)
            verify(!find(section, "eqImportFailure").visible)
            verify(!find(section, "eqImportSkipped").visible)
        }

        function test_b_successWithSkippedLinesScrolls() {
            verify(EqImport.importFile(fixtureDir + "/autoeq_mixed.txt"))
            compare(Equalizer.currentName, "autoeq_mixed")
            compare(find(section, "eqImportSuccess").text, "已匯入「autoeq_mixed」：10 段，前級增益 0.0 dB。")
            const note = find(section, "eqImportPreampNote")
            verify(note.visible)
            compare(note.text, "前級增益 +2.0 dB 超出範圍，改用 0 dB。")
            const list = find(section, "eqImportSkipped")
            verify(list.visible)
            compare(list.count, 11)
            // 超過 10 列：高度固定 10 列、可以捲
            compare(list.height, 10 * list.itemAtIndex(0).height)
            verify(list.interactive)
            compare(list.itemAtIndex(0).text, "第 7 行　Filter 4: ON LP Fc 18000 Hz Q 0.71　不支援的濾波器類型")
            compare(list.contentY, 0)
            // 一格滾輪往下（視窗可能比分區矮，直接交給 WheelScroll）
            const moved = find(list, "eqImportSkippedWheel").scroll(
                { angleDelta: Qt.point(0, -120), pixelDelta: Qt.point(0, 0), accepted: true })
            verify(moved > 0)
            verify(list.contentY > 0)
            list.contentY = 0
            verify(!find(section, "eqImportFailure").visible)
            grab(frame, "import_success_void")
            ThemeController.mode = "paper"
            wait(50)
            grab(frame, "import_success_paper")
        }

        function test_c_successWithoutSkipped() {
            verify(EqImport.importFile(fixtureDir + "/autoeq_ten.txt"))
            compare(find(section, "eqImportSuccess").text, "已匯入「autoeq_ten」：10 段，前級增益 −6.2 dB。")
            verify(!find(section, "eqImportPreampNote").visible)
            verify(!find(section, "eqImportSkipped").visible)
            compare(Equalizer.preamp, -6.2)
        }

        function test_d_failureKeepsCurrentPreset() {
            Equalizer.addPreset()
            const before = Equalizer.currentName
            const count = Equalizer.presets.length
            verify(!EqImport.importFile(fixtureDir + "/autoeq_unsupported.txt"))
            const failure = find(section, "eqImportFailure")
            verify(failure.visible)
            compare(failure.text, "無法匯入「autoeq_unsupported.txt」：沒有可匯入的濾波器。")
            compare(failure.color, Theme.signal)
            verify(!find(section, "eqImportSuccess").visible)
            verify(!find(section, "eqImportSkipped").visible)
            compare(Equalizer.currentName, before)
            compare(Equalizer.presets.length, count)
            grab(frame, "import_failure_void")
        }

        function test_e_nextImportReplacesResult() {
            verify(!EqImport.importFile(fixtureDir + "/autoeq_unsupported.txt"))
            verify(EqImport.importFile(fixtureDir + "/autoeq_ten.txt"))
            verify(!find(section, "eqImportFailure").visible)
            verify(find(section, "eqImportSuccess").visible)
        }
    }
}
