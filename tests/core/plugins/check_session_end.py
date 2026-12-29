#!/usr/bin/env python3
"""T-204（P-132）：播放中登出或關機不把第三方外掛當成當掉；登出被取消時標記照舊。

用法：python check_session_end.py <AuralisPlayer.exe> <資料夾> <fake_plugin_holdplay.dll>
不真的登出：只對自己啟動的主程式的視窗送 WM_QUERYENDSESSION、WM_ENDSESSION（視窗隱藏啟動，要用 Windows
平台外掛才收得到訊息）。
1. 播放中：WM_QUERYENDSESSION＋WM_ENDSESSION(FALSE)（登出被取消）→ crash-playing.json 還在、還在執行。
2. WM_QUERYENDSESSION＋WM_ENDSESSION(TRUE)，訊息一回來就結束行程（Windows 也是這樣）→ 標記已經不在。
3. 下一次啟動外掛照常啟用，沒有 crash-disabled.json。
"""
from __future__ import annotations

import ctypes
import json
import os
import subprocess
import sys
from ctypes import wintypes
from pathlib import Path

import app_plugin_tools as tools

PLUGIN_ID = "HoldPlay"
WM_QUERYENDSESSION, WM_ENDSESSION = 0x0011, 0x0016
ENDSESSION_LOGOFF = 0x80000000
SMTO_ABORTIFHUNG = 0x0002

user32 = ctypes.WinDLL("user32", use_last_error=True)
EnumProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
user32.SendMessageTimeoutW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM,
                                       ctypes.c_size_t, wintypes.UINT, wintypes.UINT,
                                       ctypes.POINTER(ctypes.c_size_t)]
user32.SendMessageTimeoutW.restype = ctypes.c_ssize_t


def qt_windows(pid: int) -> list[tuple[int, str, bool]]:
    """這個行程的 Qt 最上層視窗：（視窗, 類別名稱, 看得到）。"""
    found = []

    @EnumProc
    def visit(hwnd, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        name = ctypes.create_unicode_buffer(256)
        user32.GetClassNameW(hwnd, name, 256)
        if owner.value == pid and name.value.startswith("Qt") and "QWindow" in name.value:
            found.append((hwnd, name.value, bool(user32.IsWindowVisible(hwnd))))
        return True

    user32.EnumWindows(visit, 0)
    return found


def send(hwnd: int, message: int, wparam: int) -> tuple[bool, int]:
    result = ctypes.c_size_t()
    ok = user32.SendMessageTimeoutW(hwnd, message, wparam, ENDSESSION_LOGOFF, SMTO_ABORTIFHUNG,
                                    20000, ctypes.byref(result))
    return bool(ok), result.value


def main() -> int:
    exe, data_dir, dll = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    tools.fresh_dir(data_dir)
    tools.install_trusted(data_dir, PLUGIN_ID, dll)
    tools.select_output(data_dir, PLUGIN_ID)
    wav = tools.make_wav(data_dir / "test.wav", 120)
    marker = data_dir / "plugins" / "crash-playing.json"

    hidden = subprocess.STARTUPINFO()
    hidden.dwFlags = subprocess.STARTF_USESHOWWINDOW
    hidden.wShowWindow = subprocess.SW_HIDE
    app, problem = tools.start_and_play(exe, data_dir, PLUGIN_ID, wav, startupinfo=hidden,
                                        env={**os.environ, "QT_QPA_PLATFORM": "windows"})
    if problem:
        return tools.finish([problem])
    problems = []
    try:
        if not tools.wait_until(marker.exists, 30):
            return tools.finish(["播放開始後沒有寫 crash-playing.json"])
        windows = qt_windows(app.pid)
        print("視窗：", windows)
        if not windows:
            return tools.finish(["找不到主程式的視窗"])
        hwnd = windows[0][0]

        print("取消登出：", send(hwnd, WM_QUERYENDSESSION, 0), send(hwnd, WM_ENDSESSION, 0))
        if not marker.exists():
            problems.append("登出被取消後 crash-playing.json 不在了")
        if app.poll() is not None:
            return tools.finish(problems + ["登出被取消後程式結束了"])

        asked = send(hwnd, WM_QUERYENDSESSION, 0)
        ended = send(hwnd, WM_ENDSESSION, 1)
        app.kill()
        print("登出：", asked, ended)
        if not (asked == (True, 1) and ended[0]):
            problems.append(f"主程式沒有正常回應登出訊息：{asked}、{ended}")
    finally:
        tools.stop(app)
    if marker.exists():
        problems.append("登出時播放中，crash-playing.json 留了下來")

    code, report, output = tools.self_check(exe, data_dir)
    entry = tools.plugin_entry(report, PLUGIN_ID)
    print(f"下一次：結束碼 {code}，外掛", json.dumps(entry, ensure_ascii=False))
    if code != 0 or entry.get("state") != "enabled":
        problems.append(f"登出後下一次啟動外掛沒有照常啟用（結束碼 {code}）：{output[:500]}")
    if (data_dir / "plugins" / "crash-disabled.json").exists():
        problems.append("登出被當成外掛當掉，記進 crash-disabled.json")
    return tools.finish(problems)


if __name__ == "__main__":
    sys.exit(main())
