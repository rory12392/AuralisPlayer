import QtQuick
import QtTest
import Auralis.Ui

// 設定頁「外掛」分區的第三方外掛（US-25，T-178）：新狀態與原因、手動重新啟用、匯入分流
// （官方／第三方／介面版本不相容）、安裝警告 S-20 的焦點與 Esc、重新確認，與啟動時的通知列。
// Plugins 背後是假的外掛管理（pluginsProbe）；系統的開檔對話框不開，選檔的結果直接交給 Plugins.importFile。
Item {
    id: root
    width: 960
    height: 900

    SettingsPlugins {
        id: plugins
        width: 720
    }

    // 主視窗的通知列（啟動時自動停用的第三方外掛）
    NoticeBar {
        id: noticeBar
        anchors.bottom: parent.bottom
        width: parent.width
    }

    TestCase {
        name: "PluginsThirdParty"
        when: windowShown

        // 清單改變時 Repeater 重建列，舊列晚一點才刪：先讓延後的刪除跑完再找
        function item(name) {
            wait(0)
            const found = findChild(plugins, name)
            verify(found !== null, name)
            return found
        }

        function thirdParty(id, state, extra) {
            return Object.assign({ id: id, name: id + " 外掛", type: "dsp", version: "1.2.0",
                                   state: state, pending: "none", thirdParty: true,
                                   folder: testTmpDir + "/t-178/" + id }, extra || {})
        }

        function dialog() {
            return item("thirdPartyPluginDialog")
        }

        function focused() {
            return root.Window.activeFocusItem
        }

        function init() {
            pluginsProbe.reset()
        }

        function test_third_party_states() {
            pluginsProbe.setPlugins([
                thirdParty("OldEq", "versionMismatch", { pluginAbi: 1, appAbi: 2 }),
                thirdParty("InitEq", "initFailed"),
                thirdParty("CrashEq", "suspectedCrash"),
                thirdParty("ChangedEq", "fileChanged",
                           { reason: "外掛資料夾的檔案和上次確認時不同（新增了 dep.dll），重新確認後才會載入" }),
                thirdParty("NewEq", "fileChanged", { reason: "還沒有確認這個第三方外掛，確認後才會載入" }),
                { id: "AuralisUpsampler", name: "升頻（libsoxr）", type: "dsp", version: "0.1.0",
                  state: "enabled", pending: "none", builtin: true }
            ])
            // AC-25-2：第三方的列在「<類型>　<版本>」後接「　第三方」，官方的照舊
            compare(item("pluginType-OldEq").text, "處理器　1.2.0　第三方")
            compare(item("pluginType-AuralisUpsampler").text, "處理器　0.1.0")
            // AC-25-1：介面版本不相容，沒有「啟用」，原因寫兩個版本
            compare(item("pluginState-OldEq").text, "介面版本不相容")
            compare(item("pluginState-OldEq").variant, "signal")
            compare(item("pluginReason-OldEq").text,
                    "這個外掛用介面版本 1，程式需要版本 2。請向外掛作者取得新版。")
            verify(!item("pluginEnabled-OldEq").visible)
            verify(!item("pluginReconfirm-OldEq").visible)
            // AC-25-3：兩種自動停用，可以勾回「啟用」
            compare(item("pluginState-InitEq").text, "初始化失敗，已停用")
            compare(item("pluginState-InitEq").variant, "signal")
            compare(item("pluginReason-InitEq").text,
                    "上次啟動時這個外掛沒有完成初始化。確定問題已解決時可以重新勾選「啟用」，重新啟動後生效。")
            verify(item("pluginEnabled-InitEq").visible)
            verify(!item("pluginEnabled-InitEq").checked)
            compare(item("pluginState-CrashEq").text, "疑似造成當掉，已停用")
            compare(item("pluginReason-CrashEq").text,
                    "上次程式在播放中異常結束時，這個外掛正在使用。確定和它無關時可以重新勾選「啟用」，重新啟動後生效。")
            verify(item("pluginEnabled-CrashEq").visible)
            // 檔案已變更：「啟用」換成「重新確認…」；未確認時同一個標籤，原因用外掛管理給的
            compare(item("pluginState-ChangedEq").text, "檔案已變更，未載入")
            compare(item("pluginState-ChangedEq").variant, "signal")
            compare(item("pluginReason-ChangedEq").text,
                    "外掛資料夾的檔案和你上次確認時不同。重新確認後才會載入。")
            verify(!item("pluginEnabled-ChangedEq").visible)
            verify(item("pluginReconfirm-ChangedEq").visible)
            compare(item("pluginState-NewEq").text, "檔案已變更，未載入")
            compare(item("pluginReason-NewEq").text, "還沒有確認這個第三方外掛，確認後才會載入")
            verify(item("pluginReconfirm-NewEq").visible)
            // 官方外掛沒有原因行
            verify(!item("pluginReason-AuralisUpsampler").visible)
        }

        function test_manual_reenable() {
            // AC-25-3：勾回「啟用」就是手動重新啟用（外掛管理同時清掉自動停用紀錄），重新啟動後生效
            pluginsProbe.setPlugins([thirdParty("CrashEq", "suspectedCrash")])
            mouseClick(item("pluginEnabled-CrashEq"))
            compare(pluginsProbe.calls, ["enable:CrashEq:true"])
            compare(item("pluginPending-CrashEq").text, "重新啟動後啟用")
            verify(item("pluginEnabled-CrashEq").checked)
            compare(Plugins.message, "重新啟動後生效。")
        }

        function test_import_third_party_keyboard() {
            // AC-25-2：選到第三方 → 先開 S-20；預設焦點在「取消」，Tab 到「安裝第三方外掛」，Enter 安裝
            const dir = pluginsProbe.makePluginFolder("thirdparty", true)
            pluginsProbe.setInspection({ id: "MyEq", name: "我的等化器", type: "dsp", version: "2.0.1",
                                         official: false, digest: "abc123" })
            item("pluginsImport").forceActiveFocus()
            Plugins.importFile("file:///" + dir + "/plugin.json")
            compare(pluginsProbe.calls, [])
            tryCompare(dialog(), "opened", true)
            compare(dialog().title, "安裝第三方外掛「我的等化器」")
            compare(item("thirdPartyType").text, "處理器")
            compare(item("thirdPartyVersion").text, "2.0.1")
            compare(item("thirdPartyAbi").text, "2")
            // 數值用等寬小字（介面規範 §2.4），不是沒指定字級的基本字族（T-239）
            for (const name of ["thirdPartyVersion", "thirdPartyAbi", "thirdPartyFolder"]) {
                compare(item(name).font.family, Theme.monoSmall.family)
                compare(item(name).font.pixelSize, Theme.textSmall)
            }
            compare(item("thirdPartyFolder").text.replace(/\\/g, "/"), dir)
            verify(item("thirdPartyWarning").text.indexOf("不受本程式「只連線到 LRCLIB」的保證約束") > 0)
            compare(item("thirdPartyNote").text,
                    "只安裝你信任的作者提供的外掛。安裝後重新啟動才會載入，之後可以在外掛分區停用或移除。")
            compare(focused().text, "取消")
            keyClick(Qt.Key_Tab)
            compare(focused().text, "安裝第三方外掛")
            compare(focused().variant, "solid")
            keyClick(Qt.Key_Return)
            tryCompare(dialog(), "visible", false)
            compare(pluginsProbe.calls, ["importConfirmed:" + dir + "/plugin.json"])
            // P-140：對話框開啟時看到的那一份的 id 與摘要一起帶回去
            compare(pluginsProbe.confirmations, ["MyEq:abc123"])
            compare(Plugins.message, "重新啟動後生效。")
            verify(!Plugins.messageIsError)
            tryVerify(() => item("pluginsImport").activeFocus)
        }

        function test_changed_after_confirm() {
            // P-140：確認之後外掛被改了，外掛管理拒絕，結果行寫原因、清單不變
            const dir = pluginsProbe.makePluginFolder("thirdparty", true)
            pluginsProbe.setInspection({ id: "MyEq", name: "我的等化器", official: false,
                                         digest: "abc123" })
            Plugins.importFile("file:///" + dir + "/plugin.json")
            tryCompare(dialog(), "opened", true)
            pluginsProbe.failNext("外掛在確認之後被改了，請再匯入一次")
            keyClick(Qt.Key_Tab)
            keyClick(Qt.Key_Return)
            tryCompare(dialog(), "visible", false)
            compare(pluginsProbe.confirmations, ["MyEq:abc123"])
            compare(Plugins.message, "外掛在確認之後被改了，請再匯入一次")
            verify(Plugins.messageIsError)
            verify(findChild(plugins, "pluginState-MyEq") === null)
        }

        function test_reconfirm_not_importable() {
            // P-144：現在的內容不能確認（例：檔案太大）時直接寫原因，不開 S-20
            const dir = pluginsProbe.makePluginFolder("ChangedEq", true)
            const reason = "外掛的檔案 big.bin 超過 256 MiB，不能確認"
            pluginsProbe.setInspection({ id: "ChangedEq", name: "ChangedEq 外掛", official: false,
                                         importable: false, reason: reason })
            pluginsProbe.setPlugins([thirdParty("ChangedEq", "fileChanged", { folder: dir })])
            mouseClick(item("pluginReconfirm-ChangedEq"))
            compare(Plugins.message, reason)
            verify(Plugins.messageIsError)
            verify(!dialog().visible)
            compare(pluginsProbe.calls, [])
        }

        function test_import_third_party_escape() {
            // Esc 關閉、不安裝，焦點回到「匯入外掛…」
            const dir = pluginsProbe.makePluginFolder("thirdparty", true)
            pluginsProbe.setInspection({ id: "MyEq", name: "我的等化器", official: false })
            item("pluginsImport").forceActiveFocus()
            Plugins.importFile("file:///" + dir + "/plugin.json")
            tryCompare(dialog(), "opened", true)
            keyClick(Qt.Key_Escape)
            tryCompare(dialog(), "visible", false)
            compare(pluginsProbe.calls, [])
            tryVerify(() => item("pluginsImport").activeFocus)
        }

        function test_import_routes() {
            const dir = pluginsProbe.makePluginFolder("routes", true)
            // 官方 id 但雜湊不符：照舊「檔案不符」，不開 S-20
            pluginsProbe.failNext("不是這個版本的官方外掛（檔案不符）")
            Plugins.importFile("file:///" + dir + "/plugin.json")
            compare(pluginsProbe.calls, ["import:" + dir + "/plugin.json"])
            compare(Plugins.message, "不是這個版本的官方外掛（檔案不符）")
            verify(!dialog().visible)
            // 第三方、介面版本不相容：不開 S-20，結果行直接寫原因
            pluginsProbe.setInspection({ id: "OldEq", name: "舊等化器", abi: 1, appAbi: 2,
                                         official: false, importable: false,
                                         reason: "外掛介面版本 1，這一版需要 2，請更新外掛" })
            Plugins.importFile("file:///" + dir + "/plugin.json")
            compare(pluginsProbe.calls.length, 1)
            compare(Plugins.message, "無法匯入「舊等化器」：介面版本不相容（外掛 1，程式 2）。")
            verify(Plugins.messageIsError)
            verify(!dialog().visible)
            // 第三方的其他問題（例：主程式版本）：寫外掛管理給的原因，不開 S-20
            pluginsProbe.setInspection({ id: "NewEq", name: "新等化器", official: false,
                                         importable: false,
                                         reason: "外掛需要主程式 9.0.0 以上，這一版是 1.4.0，請更新主程式" })
            Plugins.importFile("file:///" + dir + "/plugin.json")
            compare(Plugins.message, "外掛需要主程式 9.0.0 以上，這一版是 1.4.0，請更新主程式")
            verify(!dialog().visible)
            compare(pluginsProbe.calls.length, 1)
        }

        function test_reconfirm() {
            // 「檔案已變更」→「重新確認…」開重新確認版的 S-20，「確認並載入」後重新啟動才載入
            const dir = pluginsProbe.makePluginFolder("ChangedEq", true)
            pluginsProbe.setInspection({ id: "ChangedEq", name: "ChangedEq 外掛", type: "dsp",
                                         version: "1.2.0", official: false, digest: "def456" })
            pluginsProbe.setPlugins([thirdParty("ChangedEq", "fileChanged", { folder: dir })])
            mouseClick(item("pluginReconfirm-ChangedEq"))
            tryCompare(dialog(), "opened", true)
            compare(dialog().title,"重新確認第三方外掛「ChangedEq 外掛」")
            compare(item("thirdPartyFolder").text.replace(/\\/g, "/"), dir)
            compare(focused().text, "取消")
            keyClick(Qt.Key_Tab)
            compare(focused().text, "確認並載入")
            compare(focused().variant, "solid")
            keyClick(Qt.Key_Return)
            tryCompare(dialog(), "visible", false)
            compare(pluginsProbe.calls, ["reconfirm:ChangedEq"])
            compare(pluginsProbe.confirmations, ["ChangedEq:def456"])
            compare(item("pluginPending-ChangedEq").text, "重新啟動後啟用")
            verify(!item("pluginReconfirm-ChangedEq").visible)
            // 取消時不做任何事，焦點回到「重新確認…」
            pluginsProbe.setPlugins([thirdParty("ChangedEq", "fileChanged", { folder: dir })])
            mouseClick(item("pluginReconfirm-ChangedEq"))
            tryCompare(dialog(), "opened", true)
            keyClick(Qt.Key_Escape)
            tryCompare(dialog(), "visible", false)
            compare(pluginsProbe.calls, ["reconfirm:ChangedEq"])
            tryVerify(() => item("pluginReconfirm-ChangedEq").activeFocus)
        }

        function test_startup_notice() {
            // AC-25-3：這次啟動被自動停用的第三方外掛，主視窗通知列（error，要手動關）＋「外掛設定」
            if (noticeBar.shown) {
                Notifier.dismiss(Notifier.current.id)
            }
            pluginsProbe.announce()
            verify(!noticeBar.shown) // 沒有被自動停用的就不通知
            pluginsProbe.setAutoDisabled([{ id: "InitEq", name: "我的等化器", kind: "initFailed" }])
            pluginsProbe.announce()
            compare(Notifier.current.text, "外掛「我的等化器」上次啟動時沒有完成初始化，已停用。")
            compare(Notifier.current.kind, "error")
            compare(Notifier.current.actionText, "外掛設定")
            verify(noticeBar.shown)
            verify(noticeBar.isError)
            Notifier.triggerAction(Notifier.current.id)
            compare(pluginsProbe.calls, ["openSettings"])
            Notifier.dismiss(Notifier.current.id)

            pluginsProbe.setAutoDisabled([{ id: "CrashEq", name: "混音器", kind: "suspectedCrash" }])
            pluginsProbe.announce()
            compare(Notifier.current.text,
                    "程式上次在播放中異常結束，當時使用中的第三方外掛「混音器」已先停用。")
            Notifier.dismiss(Notifier.current.id)

            // 好幾個時一則列出名稱（「、」連接）
            pluginsProbe.setAutoDisabled([{ id: "A", name: "甲", kind: "suspectedCrash" },
                                          { id: "B", name: "乙", kind: "suspectedCrash" }])
            pluginsProbe.announce()
            compare(Notifier.current.text,
                    "程式上次在播放中異常結束，當時使用中的第三方外掛「甲、乙」已先停用。")
            Notifier.dismiss(Notifier.current.id)
            pluginsProbe.setAutoDisabled([{ id: "A", name: "甲", kind: "initFailed" },
                                          { id: "B", name: "乙", kind: "initFailed" },
                                          { id: "C", name: "丙", kind: "suspectedCrash" }])
            pluginsProbe.announce()
            compare(Notifier.current.text,
                    "外掛「甲、乙」上次啟動時沒有完成初始化，已停用。"
                    + "程式上次在播放中異常結束，當時使用中的第三方外掛「丙」已先停用。")
            Notifier.dismiss(Notifier.current.id)
        }
    }
}
