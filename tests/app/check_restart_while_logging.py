#!/usr/bin/env python3
"""T-259：日誌寫不出去時，關掉程式後馬上再開一次可以開；登出不會被拖住。

用法：python check_restart_while_logging.py <AuralisPlayer.exe> <資料夾> <fake_plugin_holdplay.dll>
讓日誌停住的方法：主程式的 stderr 接到管道，視窗開好後塞滿它、不再讀，寫檔執行緒就停在 stderr。
（從一開始就塞滿的話，主程式開視窗時也會卡住，不是要測的情況。）
主程式隱藏啟動，記住的輸出是假外掛的，也不播放，不碰真的裝置。
1. 關掉停住的主程式：還在等日誌（行程還在）時再開一次，新的照常開好、正常結束，舊的最後也自己結束。
2. 對停住的主程式的每個視窗送 WM_ENDSESSION：只等一次短時限，合計幾秒內就回應。不送前面的
   WM_QUERYENDSESSION：Qt 收到時會 fflush 全部的串流，會等這裡停住的 stderr；日誌檔不是 C 的串流，
   真的硬碟忙時沒有這個問題。
"""
from __future__ import annotations

import msvcrt
import os
import subprocess
import sys
import threading
import time
from ctypes import POINTER, WinDLL, byref, c_void_p, wintypes
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "core" / "plugins"))
import app_plugin_tools as tools  # noqa: E402
from check_session_end import WM_ENDSESSION, qt_windows, send  # noqa: E402

PLUGIN_ID = "HoldPlay"
STARTED_LINE = "啟動 AuralisPlayer"
OPENED_LINE = "開啟 1 個路徑"
WM_NULL, WM_CLOSE = 0x0000, 0x0010
PIPE_WAIT, PIPE_NOWAIT = 0, 1

kernel32 = WinDLL("kernel32", use_last_error=True)
kernel32.SetNamedPipeHandleState.argtypes = [wintypes.HANDLE, POINTER(wintypes.DWORD),
                                             c_void_p, c_void_p]


def start(exe: str, data_dir: Path, stderr: int) -> subprocess.Popen:
    hidden = subprocess.STARTUPINFO()
    hidden.dwFlags = subprocess.STARTF_USESHOWWINDOW
    hidden.wShowWindow = subprocess.SW_HIDE
    return subprocess.Popen([exe, "--data-dir", str(data_dir)], startupinfo=hidden, stderr=stderr,
                            env={**os.environ, "QT_QPA_PLATFORM": "windows"})


def windows_of(app: subprocess.Popen) -> list[int]:
    """主程式的視窗；隱藏啟動，所以不看得不得見。"""
    return [hwnd for hwnd, _, _ in qt_windows(app.pid)]


def wait_ready(app: subprocess.Popen) -> str:
    """等到主程式開好視窗、開始處理訊息；回傳問題。"""
    if not tools.wait_until(lambda: windows_of(app) or app.poll() is not None, 60):
        return "主程式沒有開好視窗"
    if app.poll() is not None:
        return f"主程式自己結束了（結束碼 {app.returncode}）"
    if not send(windows_of(app)[0], WM_NULL, 0)[0]:
        return "主程式沒有開始處理訊息"
    return ""


def close_windows(app: subprocess.Popen, seconds: float) -> bool:
    """關掉主程式的視窗。剛建好、還沒顯示的視窗關了不算，所以一直送到視窗都不在。"""
    def closed() -> bool:
        for hwnd in windows_of(app):
            send(hwnd, WM_CLOSE, 0)
        return not windows_of(app)
    return tools.wait_until(closed, seconds)


class StuckApp:
    """日誌可以停住的主程式：stderr 先有人讀，stick() 之後塞滿、不再讀。"""

    def __init__(self, exe: str, data_dir: Path) -> None:
        self.read_end, self.write_end = os.pipe()
        self.stopping = False
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()
        self.data_dir = data_dir
        self.app = start(exe, data_dir, self.write_end)

    def _read(self) -> None:
        while os.read(self.read_end, 65536) and not self.stopping:
            pass

    def _set_mode(self, mode: int) -> None:
        if not kernel32.SetNamedPipeHandleState(msvcrt.get_osfhandle(self.write_end),
                                                byref(wintypes.DWORD(mode)), None, None):
            raise OSError("SetNamedPipeHandleState 失敗")

    def _fill(self) -> None:
        try:
            while os.write(self.write_end, b"."):
                pass
        except OSError:
            pass  # 滿了

    def stick(self) -> str:
        """讓日誌停住；回傳問題。"""
        # 塞的時候改成不等待（和主程式共用的狀態），不然這裡也會停住；還有人讀的時候改才不會卡
        self._set_mode(PIPE_NOWAIT)
        self.stopping = True
        self._fill()  # 也叫醒讀的執行緒，它讀完這次就結束
        self.reader.join(10)
        self._fill()
        self._set_mode(PIPE_WAIT)
        # 交一個不存在的檔案，讓它記一行：先寫進檔案，再停在 stderr
        with open(tools.pipe_name(self.data_dir), "wb") as pipe:
            pipe.write(b"AURALIS-OPEN 1\n" + str(self.data_dir / "沒有這個檔.wav").encode("utf-8"))
        if not tools.wait_until(lambda: OPENED_LINE in tools.log_text(self.data_dir), 30):
            return f"日誌裡一直沒有「{OPENED_LINE}」"
        return ""

    def close(self) -> None:
        tools.stop(self.app)
        os.close(self.write_end)
        self.reader.join(10)
        os.close(self.read_end)


def starts(data_dir: Path) -> int:
    return tools.log_text(data_dir).count(STARTED_LINE)


def check_restart(exe: str, data_dir: Path) -> list[str]:
    stuck = StuckApp(exe, data_dir)
    old = stuck.app
    new = None
    try:
        if problem := wait_ready(old) or stuck.stick():
            return [problem]
        gone = close_windows(old, 30)
        closed = time.monotonic()
        if not gone or old.poll() is not None:
            return [f"關掉視窗後沒有停在等日誌（結束碼 {old.poll()}），這項測試沒有測到東西"]
        # 視窗不見到開始等日誌之間還要收拾服務，所以可以多試幾次；每次都要在舊的還在時試
        while old.poll() is None:
            new = start(exe, data_dir, subprocess.DEVNULL)
            tools.wait_until(lambda: starts(data_dir) == 2 or new.poll() is not None, 30)
            if new.poll() is None:
                break
            print(f"再開一次沒有開成，結束碼 {new.returncode}")
        waiting = old.poll() is None
        print(f"關掉後 {time.monotonic() - closed:.1f} 秒再開好，舊的還在等日誌：{waiting}")
        if not waiting:
            return ["舊的還在等日誌時，再開一次開不起來"]
        problems = []
        if problem := wait_ready(new):
            problems.append(f"新開的：{problem}")
        close_windows(new, 30)
        try:
            print("結束碼（新、舊）：", new.wait(30), old.wait(30))
            if (new.returncode, old.returncode) != (0, 0):
                problems.append(f"結束碼不是 0（新 {new.returncode}、舊 {old.returncode}）")
        except subprocess.TimeoutExpired as error:
            problems.append(f"沒有自己結束：{error}")
        lines = tools.log_text(data_dir).splitlines()
        if not lines or STARTED_LINE not in lines[0]:
            problems.append("日誌的第一行被蓋掉了")
        problems += [f"日誌有錯誤：{line}" for line in lines if "[ERROR]" in line]
        return problems
    finally:
        if new is not None:
            tools.stop(new)
        stuck.close()


def check_logoff(exe: str, data_dir: Path) -> list[str]:
    stuck = StuckApp(exe, data_dir)
    try:
        if problem := wait_ready(stuck.app) or stuck.stick():
            return [problem]
        windows = windows_of(stuck.app)
        begin = time.monotonic()
        replies = [send(hwnd, WM_ENDSESSION, 1)[0] for hwnd in windows]
        seconds = time.monotonic() - begin
        print(f"登出：{len(windows)} 個視窗，合計 {seconds:.1f} 秒，回應 {replies}")
        # 等日誌 2 秒；其餘是既有的存視窗狀態，硬碟忙時會久一點
        if not windows or not all(replies) or seconds > 8:
            return [f"日誌停住時登出被拖住（{seconds:.1f} 秒，回應 {replies}）"]
        if seconds < 1.5:
            return [f"登出時沒有等日誌寫完（{seconds:.1f} 秒）"]
        return []
    finally:
        stuck.close()


def main() -> int:
    exe, data_dir, dll = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    problems = []
    for check in (check_restart, check_logoff):
        tools.fresh_dir(data_dir)
        tools.install_trusted(data_dir, PLUGIN_ID, dll)
        tools.select_output(data_dir, PLUGIN_ID)
        problems += check(exe, data_dir)
    return tools.finish(problems)


if __name__ == "__main__":
    sys.exit(main())
