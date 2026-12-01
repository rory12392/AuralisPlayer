.pragma library

// 等化器畫面的數值寫法（介面規範 §6.1 的等化器用詞）：增益一位小數、正值帶「+」、負號用 U+2212；
// 頻率整數加千分位；段號清單用「、」連起來。

function db(value) {
    const fixed = Math.abs(value).toFixed(1)
    if (Number(fixed) === 0)
        return fixed + " dB"
    return (value < 0 ? "−" : "+") + fixed + " dB"
}

function hz(value) {
    return Math.round(value).toString().replace(/\B(?=(\d{3})+(?!\d))/g, ",") + " Hz"
}

function bandList(numbers) {
    const parts = []
    for (let i = 0; i < numbers.length; ++i)
        parts.push(String(numbers[i]))
    return parts.join("、")
}

// 滑桿拖曳的值取到 0.1 dB（滑鼠落點不取 0.5 的級距，但存的值和畫面上一位小數的讀數一致）
function tenth(value) {
    return Math.round(value * 10) / 10
}
