-- 0003：等化器預設組（第二輪，M-08，AC-21-3、AC-21-4）。音訊處理模組（DSP）擁有，
-- 只經它的 ModuleDatabase 讀寫。只建新表，不動既有資料。
-- bands_json 的格式（格式版本、固定 10 段）是 DSP 的契約，驗證與讀寫在 DSP；這裡只存文字。

CREATE TABLE eq_presets (
    id INTEGER PRIMARY KEY,
    name TEXT NOT NULL UNIQUE,
    preamp_db REAL NOT NULL DEFAULT 0,
    bands_json TEXT NOT NULL,
    -- UTC Unix 毫秒
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL
);
