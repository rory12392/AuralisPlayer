#!/usr/bin/env python3
"""AC-32-7：--bench-playback 只有開發建置有，發佈建置的 --help 沒有它、exe 裡也沒有它的字串。

用法：python check_playback_bench_dev_only.py <AuralisPlayer.exe> <ON|OFF（建置設定的 AURALIS_DEV_BUILD）>
開發建置時當對照組：找得到，證明檢查有效。
"""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path


def main() -> int:
    exe, dev_build = sys.argv[1], sys.argv[2].upper() in ("ON", "1", "TRUE", "YES")
    env = dict(os.environ, QT_COMMAND_LINE_PARSER_NO_GUI_MESSAGE_BOXES="1")
    shown = subprocess.run([exe, "--help"], capture_output=True, timeout=60, env=env)
    in_help = b"--bench-playback" in shown.stdout + shown.stderr
    in_exe = "bench-playback".encode("utf-16-le") in Path(exe).read_bytes()
    print(f"開發建置：{dev_build}、--help 有：{in_help}、exe 有：{in_exe}")
    return 0 if in_help == in_exe == dev_build else 1


if __name__ == "__main__":
    sys.exit(main())
