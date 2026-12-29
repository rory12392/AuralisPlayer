pragma ComponentBehavior: Bound
import QtQuick

// 設定（畫面規格 S-16）：左邊分區清單、中間目前的分區、右邊「現在的狀態」；設定即時生效（沒有「儲存」鈕）。
// 分區：音樂資料夾 → 輸出 → 播放 → 各模組登記的區塊（UiRegistry.settingsSections，每塊各自載入，壞掉只讓
// 那一塊顯示 ErrorBlock）→ 外掛 → 外觀 → 關於。全部在開頁時載入，切換只是顯示與隱藏，
// 所以進行中的工作與還沒改對的輸入切走再回來都還在。
// 開頁參數：section＝分區名稱時開那一區；report＝open 時打開掃描報告（S-17）。
// 加核心分區：在下面的 column 放一個 SettingsSection（visible 照其他分區寫），把它的 id 與標題加進
// SettingsCatalog（指令面板的「開啟設定：…」用同一份）。
Item {
    id: settings

    // 畫面規格 S-16：一欄最寬 720；放右欄之後內容欄至少要留 620（等化器頻段表的最小寬度）
    readonly property int columnMaxWidth: 720
    readonly property int columnMinWidth: 620
    readonly property bool wide: width >= Theme.sidebarWidth + Theme.panelWidth + 2 * Theme.space8 + columnMinWidth

    property var moduleSections: UiRegistry.settingsSections
    readonly property var sections: SettingsCatalog.sections(moduleSections)
    // 使用者或開頁參數要的分區；清單裡沒有時（模組停用或還沒登記）顯示第一個
    property string requested
    readonly property string currentSection: sections.some(s => s.id === requested) ? requested : sections[0].id
    readonly property Component statusContent:
        [folders, output, playback, plugins, appearance, about].find(s => s.sectionId === currentSection)?.statusContent ?? null

    // 已經套用的開頁參數（登記處有變動時 Navigator 也會發 currentChanged，參數沒變就不動）
    property string appliedParams
    // 沒帶 section 開進來的那一筆最後停在哪一區，返回到那一筆時用
    property string plainSection

    function showSection(id) {
        if (id === settings.currentSection) {
            settings.requested = id
            return
        }
        // 焦點在要隱藏的分區裡（例：按了分區裡的「外掛設定」）或清單的舊那一列：移到清單的新那一列，
        // 看不見的元件不能留著焦點
        let hadFocus = false
        for (let at = settings.Window.activeFocusItem; at && !hadFocus; at = at.parent)
            hadFocus = at === column || at === list
        settings.requested = id
        flick.contentY = 0
        if (hadFocus)
            list.focusCurrent()
    }

    function applyParams() {
        const params = Navigator.params
        const key = JSON.stringify(params)
        if (key === settings.appliedParams)
            return
        const first = settings.appliedParams.length === 0
        if (!first && !JSON.parse(settings.appliedParams).section)
            settings.plainSection = settings.currentSection
        settings.appliedParams = key
        if (params.section)
            settings.showSection(params.section)
        else if (settings.plainSection.length > 0)
            settings.showSection(settings.plainSection)
        // 等頁面放進視窗（對話框的浮層與尺寸才算得出來）再開
        if (params.report === "open")
            Qt.callLater(report.open)
    }

    Component.onCompleted: {
        // 輸出分區的裝置清單：每次開頁重新列舉（拔掉的裝置從清單消失）
        Output.refreshDevices()
        settings.applyParams()
    }

    // 已經在設定頁時從別處開另一區（例：升頻段的「外掛設定」）或返回：頁面不會重新載入
    Connections {
        target: Navigator
        function onCurrentChanged() {
            if (Navigator.currentPage === "settings")
                settings.applyParams()
        }
    }

    SettingsSectionList {
        id: list
        objectName: "settingsSectionList"
        anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
        sections: settings.sections
        current: settings.currentSection
        onActivated: id => settings.showSection(id)
    }

    Flickable {
        id: flick
        objectName: "settingsContent"
        anchors { left: list.right; right: statusColumn.left; top: parent.top; bottom: parent.bottom }
        contentHeight: column.implicitHeight + 2 * Theme.space8
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        ScrollBar.vertical: ScrollBar {}
        WheelScroll { flickable: flick }

        Column {
            id: column
            x: Theme.space8
            y: Theme.space8
            width: Math.min(flick.width - 2 * Theme.space8, settings.columnMaxWidth)
            spacing: Theme.space8

            SettingsFolders {
                id: folders
                width: column.width
                visible: settings.currentSection === sectionId
                onReportRequested: report.open()
            }

            SettingsOutput {
                id: output
                width: column.width
                visible: settings.currentSection === sectionId
            }

            // 播放（US-32）：低干擾模式與它開啟的各項、解碼超前與裝置緩衝
            SettingsPlayback {
                id: playback
                width: column.width
                visible: settings.currentSection === sectionId
            }

            // 模組的設定區塊（例：進階輸出的 DSD 與 ReplayGain、歌詞）；模組停用時沒有
            Repeater {
                model: settings.moduleSections
                delegate: PageArea {
                    id: moduleSection
                    required property var modelData
                    readonly property string sectionId: modelData.id
                    objectName: "settingsSection-" + modelData.id
                    width: column.width
                    height: item ? item.implicitHeight : 2 * Theme.barHeight
                    visible: settings.currentSection === sectionId
                    source: modelData.source
                }
            }

            // 外掛（AC-03-0，T-104）：外掛清單、匯入、停用、移除，ASIO 外掛的下載說明與商標標示
            SettingsPlugins {
                id: plugins
                width: column.width
                visible: settings.currentSection === sectionId
            }

            // 外觀：主題（AC-19-2）與介面縮放（AC-19-4）
            SettingsAppearance {
                id: appearance
                width: column.width
                visible: settings.currentSection === sectionId
            }

            SettingsSection {
                id: about
                objectName: "settingsAbout"
                width: column.width
                visible: settings.currentSection === sectionId
                title: qsTr("關於")
                sectionId: "about"

                Flow {
                    width: parent.width
                    spacing: Theme.space8
                    Readout {
                        label: qsTr("版本")
                        value: Qt.application.version
                    }
                    Readout {
                        label: qsTr("授權")
                        value: "GPLv3"
                    }
                    // 網址用內文的等寬字，不用讀數的大字
                    Column {
                        spacing: Theme.space1
                        Accessible.role: Accessible.StaticText
                        Accessible.name: sourceLabel.text + " " + sourceUrl.text
                        Text {
                            id: sourceLabel
                            text: qsTr("原始碼")
                            font: Theme.label
                            color: Theme.inkMuted
                        }
                        Text {
                            id: sourceUrl
                            height: Theme.lineReadout
                            verticalAlignment: Text.AlignVCenter
                            text: "https://github.com/rory12392/AuralisPlayer"
                            font: Theme.monoSmall
                            color: Theme.ink
                        }
                    }
                }
                // ASIO 外掛隨主程式安裝：「關於」放 ASIO Compatible 標誌與商標聲明
                // （Steinberg 商標規則第 1 條 e 款、第 15 條，T-105）
                AsioTrademark {
                    objectName: "aboutAsioTrademark"
                    width: parent.width
                }
            }

            // 窄視窗放不下右欄：「現在的狀態」接在分區內容下面
            Loader {
                objectName: "settingsStatusInline"
                width: column.width
                active: !settings.wide && settings.statusContent !== null
                visible: active
                sourceComponent: settings.statusContent
            }
        }
    }

    Item {
        id: statusColumn
        objectName: "settingsStatusColumn"
        anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
        visible: settings.wide && settings.statusContent !== null
        width: visible ? Theme.panelWidth : 0

        Rectangle {
            anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
            width: Theme.hairline
            color: Theme.line
        }
        Loader {
            anchors { left: parent.left; right: parent.right; top: parent.top }
            anchors.margins: Theme.space6
            anchors.topMargin: Theme.space8
            active: settings.wide && settings.statusContent !== null
            sourceComponent: settings.statusContent
        }
    }

    ScanReportDialog {
        id: report
    }
}
