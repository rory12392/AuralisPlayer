#!/usr/bin/env python3
"""T-204（P-146）：主程式限制了 DLL 的搜尋位置，外掛裡只給檔名的載入不會找到目前資料夾或 PATH 的 DLL。

用法：python check_dll_search.py <AuralisPlayer.exe> <資料夾> <fake_plugin_dllsearch.dll>
假外掛的進入點用 LoadLibraryW 載入 auralis_search_probe.dll（只給檔名），載得到就回報失敗。
測試把一個真的 DLL 用這個名稱放進目前資料夾，再放進 PATH：外掛都要是 enabled。
"""
from __future__ import annotations

import json
import os
import shutil
import sys
from pathlib import Path

import app_plugin_tools as tools

PLUGIN_ID = "DllSearch"


def main() -> int:
    exe, data_dir, dll = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    tools.fresh_dir(data_dir)
    tools.install_trusted(data_dir, PLUGIN_ID, dll)
    probe_dir = data_dir / "probe"
    probe_dir.mkdir()
    shutil.copyfile(dll, probe_dir / "auralis_search_probe.dll")
    in_path = {**os.environ, "PATH": f"{probe_dir}{os.pathsep}{os.environ['PATH']}"}

    problems = []
    for place, run in (("目前資料夾", {"cwd": probe_dir}), ("PATH", {"env": in_path})):
        code, report, output = tools.self_check(exe, data_dir, **run)
        entry = tools.plugin_entry(report, PLUGIN_ID)
        print(f"DLL 在{place}：結束碼 {code}，外掛", json.dumps(entry, ensure_ascii=False))
        if code != 0 or entry.get("state") != "enabled":
            problems.append(f"從{place}載到了 DLL，或自我檢查失敗（結束碼 {code}）：{output[:500]}")
    return tools.finish(problems)


if __name__ == "__main__":
    sys.exit(main())
