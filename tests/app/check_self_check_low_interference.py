#!/usr/bin/env python3
"""AC-32-4：真的主程式 --self-check 的 JSON 有 lowInterference，三項在這台電腦上當場試都成功。

用法：python check_self_check_low_interference.py <AuralisPlayer.exe> <資料夾>
1. 全新資料夾：前兩項預設開啟、優先權預設關閉，都沒有生效（沒在播），works 都是 true，結束碼 0。
2. 設定檔打開總開關、關掉防止睡眠、節流寫壞值：effective 三項都是 true，setting 是各項自己的值
   （壞值當成預設的 true），設定檔的內容不變。
"""
from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path


def self_check(exe: str, data_dir: Path) -> tuple[int, dict]:
    run = subprocess.run([exe, "--self-check", "--data-dir", str(data_dir)],
                         capture_output=True, timeout=120)
    output = run.stdout.decode("utf-8", errors="replace")
    try:
        return run.returncode, json.loads(output)
    except json.JSONDecodeError:
        print(f"stdout 不是 JSON（結束碼 {run.returncode}）：\n{output}")
        sys.exit(1)


def item(setting: bool, effective: bool) -> dict:
    return {"setting": setting, "effective": effective, "active": False, "works": True, "error": ""}


def main() -> int:
    exe, data_dir = sys.argv[1], Path(sys.argv[2])
    shutil.rmtree(data_dir, ignore_errors=True)
    data_dir.mkdir(parents=True)
    problems = []

    def check(title: str, expected: dict) -> None:
        code, report = self_check(exe, data_dir)
        actual = report.get("lowInterference")
        print(f"{title}：", json.dumps(actual, ensure_ascii=False))
        if actual != expected:
            problems.append(f"{title}：應該是 {json.dumps(expected, ensure_ascii=False)}")
        if code != 0 or report.get("errors") != []:
            problems.append(f"{title}：結束碼 {code}、errors {report.get('errors')}")

    check("全新資料夾", {"mode": False, "powerThrottlingOff": item(True, True),
                    "preventSleep": item(True, True), "raisePriority": item(False, False)})

    settings = data_dir / "settings.ini"
    lines = ["lowInterference=true", "preventSleep=false", "powerThrottlingOff=maybe"]
    settings.write_text("[core]\n" + "\n".join(lines) + "\n", encoding="utf-8")
    check("打開總開關", {"mode": True, "powerThrottlingOff": item(True, True),
                   "preventSleep": item(False, True), "raisePriority": item(False, True)})
    after = settings.read_text(encoding="utf-8").splitlines()
    if [line for line in lines if line not in after]:
        problems.append(f"自我檢查改了設定檔：{after}")

    for problem in problems:
        print(f"失敗：{problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
