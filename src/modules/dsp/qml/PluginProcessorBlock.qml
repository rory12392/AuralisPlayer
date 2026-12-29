pragma ComponentBehavior: Bound
import QtQuick
import Auralis.Ui

// 設定頁「音訊處理」分區的「外掛處理器」段（畫面規格 S-16 第 3a 項，US-25，T-180）：
// 只有載入了固定框數處理器的 dsp 外掛時才出現（放在等化器與升頻之間）。上方一條髮絲線，下方的那一條
// 是升頻段開頭的髮絲線；小標「外掛處理器」、每個外掛一列（左邊名稱與「第三方　<版本>」，右邊「開啟」）、
// 說明一行。值都在單例 PluginProcessors，勾了立即生效，沒有「儲存」鈕；輸出面板不加列。
Column {
    id: block

    objectName: "pluginProcessorBlock"
    visible: PluginProcessors.rows.length > 0
    spacing: Theme.space3

    Rectangle {
        width: block.width
        height: Theme.hairline
        color: Theme.line
    }

    Text {
        text: qsTr("外掛處理器")
        font: Theme.label
        color: Theme.inkMuted
    }

    Repeater {
        // 用列數當 model、每列讀 rows[index]：綁清單本身的話每勾一次列就重建、鍵盤焦點會掉
        model: PluginProcessors.rows.length

        delegate: Item {
            id: row

            required property int index
            readonly property var modelData: PluginProcessors.rows[row.index]

            objectName: "pluginProcessorRow" + row.index
            width: block.width
            height: Math.max(names.implicitHeight, toggle.implicitHeight)

            Column {
                id: names
                anchors.left: parent.left
                anchors.right: toggle.left
                anchors.rightMargin: Theme.space4
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space1

                Text {
                    objectName: "pluginProcessorName"
                    width: names.width
                    text: row.modelData.name
                    font: Theme.body
                    color: Theme.ink
                    elide: Text.ElideRight
                }
                Text {
                    objectName: "pluginProcessorMeta"
                    width: names.width
                    // 第三方與版本之間是全形空白（畫面規格的寫法）
                    text: row.modelData.thirdParty
                          ? qsTr("第三方　%1").arg(row.modelData.version)
                          : row.modelData.version
                    font: Theme.monoSmall
                    color: Theme.inkMuted
                    elide: Text.ElideRight
                }
            }

            Checkbox {
                id: toggle
                objectName: "pluginProcessorEnabled"
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("開啟")
                // 每一列的標籤都是「開啟」：讀屏時帶上外掛名稱才分得出是哪一個
                Accessible.name: qsTr("開啟 %1").arg(row.modelData.name)
                checked: row.modelData.enabled
                onToggled: {
                    PluginProcessors.setEnabled(row.index, checked)
                    checked = Qt.binding(() => row.modelData.enabled)
                }
            }
        }
    }

    Text {
        objectName: "pluginProcessorNote"
        width: block.width
        text: qsTr("外掛的參數由外掛自己的設定檔決定，這裡只能開關。")
        font: Theme.small
        color: Theme.inkMuted
        wrapMode: Text.Wrap
    }
}
