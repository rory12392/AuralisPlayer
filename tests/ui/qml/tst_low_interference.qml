import QtQuick
import QtTest
import Auralis.Ui

// 單例 LowInterference（AC-32-3）從 QML 取得到、屬性綁得上；平常沒有暫緩、不限制更新率。
// 數值跟著暫緩改變由 tests/ui/test_low_interference.cpp 測。
Item {
    id: root

    readonly property int count: LowInterference.deferredCount
    readonly property int limit: LowInterference.frameRateLimit

    TestCase {
        name: "LowInterference"

        function test_defaults() {
            compare(root.count, 0)
            compare(root.limit, 0)
        }
    }
}
