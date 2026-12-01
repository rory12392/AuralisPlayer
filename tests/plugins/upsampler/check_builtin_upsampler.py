#!/usr/bin/env python3
"""T-130（AC-20-0）：主程式把官方升頻外掛當成內建外掛載入。

用法：python check_builtin_upsampler.py <AuralisPlayer.exe> <資料夾>
全新資料夾跑 --self-check：plugins 有 AuralisUpsampler，builtin 為 true、state 是 enabled（通過官方雜湊、
進入點與能力表的檢查）、type 是 dsp（設定頁的類型文字「處理器」）、名稱「升頻（libsoxr）」；結束碼 0。
"""
from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path


def main() -> int:
    exe, data_dir = sys.argv[1], Path(sys.argv[2])
    shutil.rmtree(data_dir, ignore_errors=True)
    data_dir.mkdir(parents=True)
    run = subprocess.run([exe, "--self-check", "--data-dir", str(data_dir)],
                         capture_output=True, timeout=120)
    output = run.stdout.decode("utf-8", errors="replace")
    try:
        report = json.loads(output)
    except json.JSONDecodeError:
        print(f"stdout 不是 JSON（結束碼 {run.returncode}）：\n{output}")
        return 1
    plugins = [p for p in report.get("plugins") or [] if p.get("id") == "AuralisUpsampler"]
    print("升頻外掛：", json.dumps(plugins, ensure_ascii=False))
    problems = []
    if len(plugins) != 1:
        problems.append(f"plugins 沒有剛好一個 AuralisUpsampler：{report.get('plugins')}")
    else:
        plugin = plugins[0]
        expected = {"builtin": True, "state": "enabled", "type": "dsp", "name": "升頻（libsoxr）"}
        for key, value in expected.items():
            if plugin.get(key) != value:
                problems.append(f"{key} 是 {plugin.get(key)!r}，應該是 {value!r}（{plugin.get('reason')}）")
    if run.returncode != 0 or report.get("errors"):
        problems.append(f"自我檢查失敗：結束碼 {run.returncode}、errors {report.get('errors')}")
    for problem in problems:
        print(f"失敗：{problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
