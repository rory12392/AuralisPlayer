-- 0005：波形輪廓的快取（第五輪，v1.5，AC-37-5）。核心擁有，只由核心的波形輪廓服務讀寫。
-- 只建新表，不動既有資料。內容都能從音樂檔重算，刪掉任何一列都不會少東西。

CREATE TABLE waveform_cache (
    path_key TEXT NOT NULL,
    -- 0 是整個檔案；CUE 分軌是軌號，各自一筆
    subsong INTEGER NOT NULL DEFAULT 0,
    -- 算的時候的檔案大小與修改時間（Unix 奈秒），不同就重算；CUE 分軌是 .cue 與音訊檔的和
    file_size INTEGER NOT NULL,
    file_mtime_ns INTEGER NOT NULL,
    -- 算法的版本：改算法時加一，舊的列就會重算
    algorithm INTEGER NOT NULL,
    -- 固定點數，每點一個位元組（0–255 是 0 到滿刻度的峰值）
    peaks BLOB NOT NULL,
    -- UTC Unix 毫秒
    created_at INTEGER NOT NULL,
    last_used_at INTEGER NOT NULL,
    PRIMARY KEY (path_key, subsong)
);

CREATE INDEX waveform_cache_last_used ON waveform_cache(last_used_at);
