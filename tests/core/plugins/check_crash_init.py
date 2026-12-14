#!/usr/bin/env python3
"""T-177（AC-25-3）：第三方外掛在初始化時讓程式結束，下一次啟動自動停用它、程式照常。

用法：python check_crash_init.py <AuralisPlayer.exe> <資料夾> <fake_plugin_crashinit.dll>
1. 放一個已確認（trust.json 有它的檔案清單）的第三方外掛，DLL 的進入點會 abort。
2. 第一次 --self-check：程式在載入外掛時結束（結束碼不是 0），plugins\\crash-init.json 留著。
3. 第二次：結束碼 0、errors 空的；那個外掛 state 是 initFailed、有 reason；標記已刪、
   plugins\\crash-disabled.json 記著它。
4. 第三次：仍然 initFailed、結束碼 0（自動停用會保留，不再執行它的程式碼）。
"""
from __future__ import annotations

import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path

PLUGIN_ID = "CrashInit"


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def self_check(exe: str, data_dir: Path) -> tuple[int, dict | None, str]:
    run = subprocess.run([exe, "--self-check", "--data-dir", str(data_dir)],
                         capture_output=True, timeout=120)
    output = run.stdout.decode("utf-8", errors="replace")
    try:
        return run.returncode, json.loads(output), output
    except json.JSONDecodeError:
        return run.returncode, None, output


def plugin_entry(report: dict) -> dict | None:
    found = [p for p in report.get("plugins") or [] if p.get("id") == PLUGIN_ID]
    return found[0] if len(found) == 1 else None


def main() -> int:
    exe, data_dir, dll = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    shutil.rmtree(data_dir, ignore_errors=True)
    plugins_dir = data_dir / "plugins"
    folder = plugins_dir / PLUGIN_ID
    folder.mkdir(parents=True)
    (folder / "plugin.json").write_text(json.dumps({
        "id": PLUGIN_ID, "name": "當掉測試", "type": "output", "version": "1.0.0",
        "appVersion": {"min": "0.0.1", "max": "0.0.1"}, "abi": 2, "dll": f"{PLUGIN_ID}.dll",
        "license": "MIT", "url": "https://example.invalid/"}), encoding="utf-8")
    shutil.copyfile(dll, folder / f"{PLUGIN_ID}.dll")
    files = {name: sha256(folder / name) for name in ("plugin.json", f"{PLUGIN_ID}.dll")}
    (plugins_dir / "trust.json").write_text(
        json.dumps({"version": 1, "plugins": {PLUGIN_ID: {"files": files}}}), encoding="utf-8")
    problems = []

    code, report, output = self_check(exe, data_dir)
    print(f"第一次：結束碼 {code}，crash-init.json {'在' if (plugins_dir / 'crash-init.json').exists() else '不在'}")
    if code == 0:
        problems.append(f"進入點 abort 的外掛沒有讓程式結束（結束碼 0）：{output[:500]}")
    if not (plugins_dir / "crash-init.json").exists():
        problems.append("程式在初始化時結束後沒有留下 crash-init.json")

    for run in ("第二次", "第三次"):
        code, report, output = self_check(exe, data_dir)
        if report is None:
            print(f"{run}：stdout 不是 JSON（結束碼 {code}）：\n{output}")
            return 1
        entry = plugin_entry(report)
        print(f"{run}：結束碼 {code}，外掛", json.dumps(entry, ensure_ascii=False))
        if code != 0 or report.get("errors"):
            problems.append(f"{run}自我檢查失敗：結束碼 {code}、errors {report.get('errors')}")
        if not (entry and entry.get("state") == "initFailed" and entry.get("reason")
                and entry.get("thirdParty") is True):
            problems.append(f"{run}外掛沒有列成 initFailed：{entry}")
        if (plugins_dir / "crash-init.json").exists():
            problems.append(f"{run}之後 crash-init.json 還在")
        record = plugins_dir / "crash-disabled.json"
        if not record.exists() or PLUGIN_ID not in json.loads(
                record.read_text(encoding="utf-8")).get("plugins", {}):
            problems.append(f"{run}之後 crash-disabled.json 沒有記著 {PLUGIN_ID}")

    for problem in problems:
        print(f"失敗：{problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
