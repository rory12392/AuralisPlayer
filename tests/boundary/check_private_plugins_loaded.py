#!/usr/bin/env python3
"""T-131（AC-22-1）：建置設定帶研究用外掛資料夾時，主程式把每個研究用外掛和官方升頻外掛一起載入。

用法：python check_private_plugins_loaded.py <AuralisPlayer.exe> <資料夾> <id,id…>
全新資料夾跑 --self-check：plugins 有每個研究用外掛的 id，type 是 dsp（設定頁的類型文字「處理器」）、
state 是 enabled（通過同一次建置的雜湊、進入點與能力表的檢查）、builtin 為 true；官方升頻外掛
AuralisUpsampler 也是 enabled；結束碼 0。
"""
from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path


def main() -> int:
    exe, data_dir, ids = sys.argv[1], Path(sys.argv[2]), [i for i in sys.argv[3].split(",") if i]
    shutil.rmtree(data_dir, ignore_errors=True)
    data_dir.mkdir(parents=True)
    # Debug 版的自我檢查在別的建置同時跑時要 1–2 分鐘，上限放到接近 ctest 的 300 秒
    run = subprocess.run([exe, "--self-check", "--data-dir", str(data_dir)], capture_output=True, timeout=280)
    output = run.stdout.decode("utf-8", errors="replace")
    try:
        report = json.loads(output)
    except json.JSONDecodeError:
        print(f"stdout 不是 JSON（結束碼 {run.returncode}）：\n{output}")
        return 1
    plugins = {p.get("id"): p for p in report.get("plugins") or []}
    print("外掛：", json.dumps(list(plugins.values()), ensure_ascii=False))
    problems = []
    if not ids:
        problems.append("沒有傳入研究用外掛的 id")
    for plugin_id in ids:
        plugin = plugins.get(plugin_id)
        if plugin is None:
            problems.append(f"plugins 沒有 {plugin_id}")
            continue
        for key, value in {"type": "dsp", "state": "enabled", "builtin": True}.items():
            if plugin.get(key) != value:
                problems.append(f"{plugin_id} 的 {key} 是 {plugin.get(key)!r}，應該是 {value!r}"
                                f"（{plugin.get('reason')}）")
    official = plugins.get("AuralisUpsampler")
    if official is None or official.get("state") != "enabled":
        problems.append(f"官方升頻外掛沒有一起載入：{official}")
    if run.returncode != 0 or report.get("errors"):
        problems.append(f"自我檢查失敗：結束碼 {run.returncode}、errors {report.get('errors')}")
    for problem in problems:
        print(f"失敗：{problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
