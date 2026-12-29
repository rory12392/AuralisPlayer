#!/usr/bin/env python3
"""T-204（P-135）：主程式開著時對同一個資料夾跑一次性模式，不動當掉標記；沒有開著時照舊收標記。

用法：python check_one_shot_observe.py <AuralisPlayer.exe> <資料夾> <fake_plugin_holdplay.dll>
1. 主程式用假外掛的輸出播放中（crash-playing.json 在），另外跑 --self-check 與 --screenshot：
   標記內容不變、沒有 crash-disabled.json，外掛照常啟用。
2. 直接結束主程式（標記留著）再跑 --self-check：照舊收標記，外掛是 suspectedCrash。
"""
from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path

import app_plugin_tools as tools

PLUGIN_ID = "HoldPlay"


def main() -> int:
    exe, data_dir, dll = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    tools.fresh_dir(data_dir)
    tools.install_trusted(data_dir, PLUGIN_ID, dll)
    tools.select_output(data_dir, PLUGIN_ID)
    wav = tools.make_wav(data_dir / "test.wav", 120)
    plugins_dir = data_dir / "plugins"
    marker, record = plugins_dir / "crash-playing.json", plugins_dir / "crash-disabled.json"

    app, problem = tools.start_and_play(exe, data_dir, PLUGIN_ID, wav)
    if problem:
        return tools.finish([problem])
    problems = []
    try:
        if not tools.wait_until(marker.exists, 30):
            return tools.finish(["播放開始後沒有寫 crash-playing.json"])
        before = tools.read_marker(marker)

        def check(name: str) -> None:
            if before is None or tools.read_marker(marker) != before:
                problems.append(f"{name}動了執行中主程式的 crash-playing.json")
            if record.exists():
                problems.append(f"{name}寫了 crash-disabled.json")
            if (plugins_dir / "crash-init.json").exists():
                problems.append(f"{name}留下 crash-init.json")
            if app.poll() is not None:
                problems.append(f"{name}期間主程式結束了（{app.returncode}）")

        code, report, output = tools.self_check(exe, data_dir)
        entry = tools.plugin_entry(report, PLUGIN_ID)
        print(f"主程式開著時 --self-check：結束碼 {code}，外掛", json.dumps(entry, ensure_ascii=False))
        if code != 0 or entry.get("state") != "enabled":
            problems.append(f"主程式開著時自我檢查不對（結束碼 {code}）：{output[:500]}")
        check("--self-check ")
        shot = subprocess.run([exe, "--data-dir", str(data_dir), "--screenshot", "shell", "--size",
                               "960x640", "--out", str(data_dir / "shot.png")],
                              capture_output=True, timeout=120)
        print(f"主程式開著時 --screenshot：結束碼 {shot.returncode}")
        if shot.returncode != 0:
            problems.append(f"截圖失敗（{shot.returncode}）")
        check("--screenshot ")
    finally:
        tools.stop(app)

    code, report, output = tools.self_check(exe, data_dir)
    entry = tools.plugin_entry(report, PLUGIN_ID)
    print(f"主程式結束後 --self-check：結束碼 {code}，外掛", json.dumps(entry, ensure_ascii=False))
    if code != 0 or entry.get("state") != "suspectedCrash" or marker.exists():
        problems.append(f"沒有別的執行個體時沒有照舊收標記（結束碼 {code}）：{output[:500]}")
    return tools.finish(problems)


if __name__ == "__main__":
    sys.exit(main())
