#!/usr/bin/env python3
"""T-204（AC-25-3，P-136）：第三方輸出外掛在播放中讓程式結束，下一次啟動自動停用它、程式照常。

用法：python check_crash_playing.py <AuralisPlayer.exe> <資料夾> <假外掛的 DLL>
假外掛是 fake_plugin_crashplay.dll（開始播放約 1 秒後當掉）或 fake_plugin_crashstart.dll
（後端的 start() 裡就當掉，T-216）。
1. 主程式選假外掛的輸出、播一首：程式結束（結束碼不是 0），crash-playing.json 完整留著、列出這個
   外掛，沒有寫到一半的暫存檔。
2. 下一次啟動（--self-check）：結束碼 0、errors 空的；外掛是 suspectedCrash、有原因；標記已刪、
   crash-disabled.json 記著它。
3. 再一次：仍然 suspectedCrash、結束碼 0。
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

import app_plugin_tools as tools

PLUGIN_ID = "CrashPlay"


def main() -> int:
    exe, data_dir, dll = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    tools.fresh_dir(data_dir)
    tools.install_trusted(data_dir, PLUGIN_ID, dll)
    tools.select_output(data_dir, PLUGIN_ID)
    wav = tools.make_wav(data_dir / "test.wav", 10)
    plugins_dir = data_dir / "plugins"
    marker, record = plugins_dir / "crash-playing.json", plugins_dir / "crash-disabled.json"

    app, problem = tools.start_and_play(exe, data_dir, PLUGIN_ID, wav)
    if problem:
        return tools.finish([problem])
    problems = []
    if not tools.wait_until(lambda: app.poll() is not None, 30):
        tools.stop(app)
        return tools.finish(["播放開始後 30 秒程式沒有當掉"])
    print(f"播放中：結束碼 {app.returncode}，crash-playing.json {'在' if marker.exists() else '不在'}")
    if app.returncode == 0:
        problems.append("外掛 abort 後結束碼是 0")
    if not marker.exists():
        problems.append("播放中當掉後沒有留下 crash-playing.json")
    elif [p["id"] for p in json.loads(marker.read_bytes())["plugins"]] != [PLUGIN_ID]:
        problems.append(f"crash-playing.json 列的不是 {PLUGIN_ID}：{marker.read_bytes()!r}")
    partial = [f"{p.name}（{p.stat().st_size} 位元組）" for p in plugins_dir.glob("crash-playing.json.*")]
    if partial:
        problems.append(f"留下寫到一半的標記：{partial}")

    for run in ("下一次", "再一次"):
        code, report, output = tools.self_check(exe, data_dir)
        entry = tools.plugin_entry(report, PLUGIN_ID)
        print(f"{run}：結束碼 {code}，外掛", json.dumps(entry, ensure_ascii=False))
        if code != 0 or report is None or report.get("errors"):
            problems.append(f"{run}自我檢查失敗（結束碼 {code}）：{output[:500]}")
        if entry.get("state") != "suspectedCrash" or not entry.get("reason"):
            problems.append(f"{run}外掛沒有列成 suspectedCrash：{entry}")
        if marker.exists():
            problems.append(f"{run}之後 crash-playing.json 還在")
        if not record.exists() or PLUGIN_ID not in json.loads(
                record.read_text(encoding="utf-8")).get("plugins", {}):
            problems.append(f"{run}之後 crash-disabled.json 沒有記著 {PLUGIN_ID}")
    return tools.finish(problems)


if __name__ == "__main__":
    sys.exit(main())
