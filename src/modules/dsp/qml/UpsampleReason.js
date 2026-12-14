.pragma library

// 上次選的升頻外掛這次沒載入時，狀態行要寫它的名稱（介面規範 S-16 第 3a 項）。核心只給已載入外掛的
// 名稱，所以沒載入的從設定頁「外掛」分區的同一份清單（單例 Plugins 的 rows）查名稱欄位。
// 不可用的原因不在這裡判斷：由 Upsample.reasonKind 依核心的外掛狀態給（T-183）。

function rowOf(rows, id) {
    for (let i = 0; i < rows.length; ++i) {
        if (rows[i].id === id)
            return rows[i]
    }
    return null
}

// 外掛的名稱；清單裡沒有時用 id
function name(rows, id) {
    const row = rowOf(rows, id)
    return row ? row.name : id
}
