import QtQuick

// 「播放」分區的「現在的狀態」（畫面規格 S-16 第 2b 項）：文字都由 LowInterference 組好。
// 系統層與緩衝的實際狀態跟著 SignalStatus 更新：只在看得到時計入觀看者，沒有人看就不讀。
StatusList {
    rows: LowInterference.statusRows

    SignalViewer {}
}
