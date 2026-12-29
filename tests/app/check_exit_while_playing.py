#!/usr/bin/env python3
"""T-260：播放中、一直在換曲時結束主程式，結束碼是 0、日誌沒有 ERROR。

用法：python check_exit_while_playing.py <AuralisPlayer.exe> <資料夾>
用開發建置的截圖模式播自己產生的短檔（輸出是 Capture，不碰真的裝置），截完圖就結束，這時還在播。
檔案每首 0.2 秒、共 60 秒：截圖時一定還沒播完，結束的每個時間點都離換曲很近。
"""
from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "core" / "plugins"))
import app_plugin_tools as tools  # noqa: E402

TRACKS = 300
FRAMES = 9600  # 48 kHz 的 0.2 秒
CLOSED = re.compile(r"輸出串流關閉：.*，([\d.]+) 秒")
EXIT_LINE = "結束，結束碼 0"


def main() -> int:
    exe, data_dir = sys.argv[1], Path(sys.argv[2])
    tools.fresh_dir(data_dir)
    music = data_dir / "music"
    music.mkdir()
    silence = tools.make_wav(data_dir / "one.wav", 1).read_bytes()
    size = FRAMES * 4
    # 標準的 44 位元組檔頭：只改兩個長度，後面留 0.2 秒
    short = (silence[:4] + (36 + size).to_bytes(4, "little") + silence[8:40]
             + size.to_bytes(4, "little") + silence[44:44 + size])
    for index in range(TRACKS):
        (music / f"{index:03}.wav").write_bytes(short)
    # 歌詞（會連線找歌詞）與系統媒體控制在測試裡不需要，停用
    (data_dir / "settings.ini").write_text(
        "[modules]\nLYR\\enabled=false\nSMTC\\enabled=false\n", encoding="utf-8")

    done = subprocess.run(
        [exe, "--data-dir", str(data_dir), "--screenshot", f"signal?queue={music}", "--size",
         "960x640", "--theme", "void", "--out", str(data_dir / "x.png")],
        capture_output=True, timeout=120)
    log = tools.log_text(data_dir)
    problems = []
    print("結束碼：", done.returncode)
    if done.returncode != 0:
        problems.append(f"結束碼是 {done.returncode}：{done.stderr[-500:]!r}")
    if EXIT_LINE not in log:
        problems.append(f"日誌裡沒有「{EXIT_LINE}」")
    problems += [f"日誌有錯誤：{line}" for line in log.splitlines() if "[ERROR]" in line]
    # 介面忙的時候跳過了一首很短的曲目，播放服務會照佇列重開裝置，所以可能不只一段
    closed = [float(seconds) for seconds in CLOSED.findall(log)]
    print("輸出串流的秒數：", closed)
    if done.returncode == 0 and not 1 < sum(closed) < 55:
        problems.append(f"結束時不是還在播，這項測試沒有測到東西：{closed}")
    return tools.finish(problems)


if __name__ == "__main__":
    sys.exit(main())
