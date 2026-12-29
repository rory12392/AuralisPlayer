#!/usr/bin/env python3
"""AC-32-4：真的主程式播放時套用系統層設定、播完後 10 秒內還原。

用法：python check_system_guard_playing.py <AuralisPlayer.exe> <資料夾> <fake_plugin_holdplay.dll>
主程式用假外掛的輸出播 1 秒的音檔（假裝置取得慢，約 7 秒播完，不碰真的裝置），從外面讀它的
優先權與省電節流：播放中是高於標準、退出節流，播完（播放中標記刪掉）過約 5 秒回到原值。
"""
from __future__ import annotations

import ctypes
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "core" / "plugins"))
import app_plugin_tools as tools  # noqa: E402

PLUGIN_ID = "HoldPlay"
NORMAL, ABOVE_NORMAL = 0x20, 0x8000
PROCESS_POWER_THROTTLING = 4  # PROCESS_INFORMATION_CLASS 的 ProcessPowerThrottling

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.GetPriorityClass.argtypes = [wintypes.HANDLE]
kernel32.GetPriorityClass.restype = wintypes.DWORD
kernel32.GetProcessInformation.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p,
                                           wintypes.DWORD]
kernel32.GetProcessInformation.restype = wintypes.BOOL


def system_state(app: subprocess.Popen) -> tuple[int, int, int]:
    """（優先權類別, 節流的 ControlMask, StateMask）。"""
    handle = int(app._handle)
    throttling = (wintypes.ULONG * 3)(1, 0, 0)  # Version、ControlMask、StateMask
    if not kernel32.GetProcessInformation(handle, PROCESS_POWER_THROTTLING, throttling,
                                          ctypes.sizeof(throttling)):
        raise ctypes.WinError(ctypes.get_last_error())
    return kernel32.GetPriorityClass(handle), throttling[1], throttling[2]


def main() -> int:
    exe, data_dir, dll = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    tools.fresh_dir(data_dir)
    tools.install_trusted(data_dir, PLUGIN_ID, dll)
    tools.select_output(data_dir, PLUGIN_ID)
    settings = data_dir / "settings.ini"
    settings.write_text(settings.read_text(encoding="utf-8").replace(
        "[core]\n", "[core]\nraisePriority=true\n"), encoding="utf-8")
    wav = tools.make_wav(data_dir / "test.wav", 1)
    marker = data_dir / "plugins" / "crash-playing.json"
    original, playing = (NORMAL, 0, 0), (ABOVE_NORMAL, 1, 0)

    app, problem = tools.start_and_play(exe, data_dir, PLUGIN_ID, wav,
                                        creationflags=subprocess.NORMAL_PRIORITY_CLASS)
    if problem:
        return tools.finish([problem])
    problems = []
    try:
        if not tools.wait_until(lambda: system_state(app) == playing, 30):
            problems.append(f"播放中沒有套用：{system_state(app)}，應該是 {playing}")
            return tools.finish(problems)
        print("播放中：", system_state(app))
        if not tools.wait_until(lambda: not marker.exists(), 60):
            return tools.finish(["音檔一直沒有播完"])
        ended = time.monotonic()
        if system_state(app) != playing:
            problems.append("播完馬上就還原了，應該等約 5 秒")
        restored = tools.wait_until(lambda: system_state(app) == original, 20)
        seconds = time.monotonic() - ended
        print(f"播完 {seconds:.1f} 秒後：", system_state(app))
        if not restored or seconds > 10:
            problems.append(f"播完 10 秒內沒有還原（{seconds:.1f} 秒）：{system_state(app)}")
    finally:
        tools.stop(app)
    return tools.finish(problems)


if __name__ == "__main__":
    sys.exit(main())
