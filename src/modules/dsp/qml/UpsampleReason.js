.pragma library

// 升頻外掛不可用的原因（介面規範 S-16 第 3a 項、S-14）：模組只拿得到「這次已載入的外掛」，
// 停用、版本不符、損毀的分別看設定頁「外掛」分區的同一份清單（單例 Plugins 的 rows）。
// 清單裡找不到這個外掛時當成損毀（主程式包裡應該要有官方的那一份）。

function rowOf(rows, id) {
    for (let i = 0; i < rows.length; ++i) {
        if (rows[i].id === id)
            return rows[i]
    }
    return null
}

// "disabled"（使用者停用）、"version"（版本不符）、"damaged"（檔案不符、格式錯誤、載入失敗、不在）
function kind(rows, id) {
    const row = rowOf(rows, id)
    if (row && row.tone === "idle")
        return "disabled"
    if (row && String(row.stateText).startsWith("版本不符"))
        return "version"
    return "damaged"
}

// 外掛的名稱；清單裡沒有時用 id
function name(rows, id) {
    const row = rowOf(rows, id)
    return row ? row.name : id
}
