-- 0004：播放紀錄（第四輪，v1.4，AC-30-1）。核心擁有，只由核心的播放紀錄服務寫入。
-- 只建新表，不動既有資料。用曲目身分（path、subsong）而不用 tracks.id：
-- 曲目被移出音樂庫或重新掃描後紀錄照樣保留，不在音樂庫的檔案（拖進來播的）也記。

CREATE TABLE play_events (
    id INTEGER PRIMARY KEY,
    path TEXT NOT NULL,
    path_key TEXT NOT NULL,
    subsong INTEGER NOT NULL DEFAULT 0,
    -- 這次播放開始的時間（UTC Unix 毫秒）
    played_at INTEGER NOT NULL,
    -- 算一次的當下已聽的時間（毫秒）
    listened_ms INTEGER NOT NULL,
    -- 曲目長度（毫秒）；不知道時 NULL
    duration_ms INTEGER
);

CREATE INDEX play_events_played_at ON play_events(played_at);
CREATE INDEX play_events_track ON play_events(path_key, subsong);
