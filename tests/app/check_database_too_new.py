#!/usr/bin/env python3
"""T-208：資料庫版本比程式新時，一次性模式照舊印出原因就結束，不跳訊息框。

用法：python check_database_too_new.py <AuralisPlayer.exe> <暫存資料夾>
跳了訊息框時沒有人按，行程不會結束，會撞到這裡的逾時。一般啟動真的會跳，所以不在這裡跑。
1. --self-check → 結束碼 1，JSON 的 errors 有版本太新的訊息。
2. --screenshot、--render（只有開發建置有）→ 結束碼 2，stderr 有版本太新的訊息，沒有輸出檔。
"""
from __future__ import annotations

import json
import os
import shutil
import sqlite3
import subprocess
import sys
from pathlib import Path

VERSION = 999
MESSAGE = f"資料庫版本 v{VERSION} 比這個程式支援的"


def run(exe: str, data: Path, *args: str) -> tuple[int, str, str]:
    env = dict(os.environ, QT_COMMAND_LINE_PARSER_NO_GUI_MESSAGE_BOXES="1")
    done = subprocess.run([exe, "--data-dir", str(data), *args], capture_output=True, timeout=30, env=env)
    return (done.returncode, done.stdout.decode("utf-8", errors="replace"),
            done.stderr.decode("utf-8", errors="replace"))


def main() -> int:
    exe, tmp = sys.argv[1], Path(sys.argv[2])
    shutil.rmtree(tmp, ignore_errors=True)
    data = tmp / "app"
    data.mkdir(parents=True)
    db = sqlite3.connect(data / "library.db")
    db.execute(f"PRAGMA user_version = {VERSION}")
    db.close()

    problems = []
    code, out, err = run(exe, data, "--self-check")
    errors = json.loads(out)["errors"] if out.strip() else []
    if code != 1 or not any(MESSAGE in e for e in errors):
        problems.append(f"--self-check：結束碼 {code}，errors {errors}，stderr {err.strip()}")

    target = tmp / "out.png"
    code, _, err = run(exe, data, "--screenshot", "shell", "--out", str(target))
    if code != 2 or MESSAGE not in err or target.exists():
        problems.append(f"--screenshot：結束碼 {code}，stderr {err.strip()}")

    help_text = "".join(run(exe, data, "--help")[1:])
    if "--render" in help_text:
        target = data / "out.wav"
        code, _, err = run(exe, data, "--render", str(tmp / "in.wav"), "--out", str(target))
        if code != 2 or MESSAGE not in err or target.exists():
            problems.append(f"--render：結束碼 {code}，stderr {err.strip()}")

    for problem in problems:
        print("失敗：" + problem)
    print("通過" if not problems else f"{len(problems)} 項失敗")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
