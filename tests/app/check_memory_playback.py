#!/usr/bin/env python3
"""AC-32-1：真的主程式照設定檔打開記憶體播放，上限也照設定。

用法：python check_memory_playback.py <AuralisPlayer.exe> <資料夾> <fake_plugin_holdplay.dll>
主程式用假外掛的輸出播 1 秒的 WAV（不碰真的裝置）。從外面看得到的是日誌：檔案超過上限時會寫一筆
「照一般方式讀檔」。檔案後面接一塊沒寫內容的附加資料，撐到比 512 MiB 大一點：
上限 512 MiB 時要有這筆日誌，設定關著時不能有。
"""
from __future__ import annotations

import ctypes
import msvcrt
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "core" / "plugins"))
import app_plugin_tools as tools  # noqa: E402

PLUGIN_ID = "HoldPlay"
FALLBACK_LINE = "照一般方式讀檔："
CLOSED_LINE = "輸出串流關閉"
PADDING = 513 * 1024 * 1024
FSCTL_SET_SPARSE = 0x900C4


def pad(wav: Path) -> None:
    """在檔尾加一個很長的附加區塊。先設成稀疏檔再寫最後一個位元組，中間不佔空間也不寫入：
    truncate() 在 Windows 會真的寫滿 513 MiB 的零，拖慢同時在跑的測試。"""
    with open(wav, "r+b") as out:
        returned = ctypes.c_ulong()
        if not ctypes.windll.kernel32.DeviceIoControl(
                ctypes.c_void_p(msvcrt.get_osfhandle(out.fileno())), FSCTL_SET_SPARSE,
                None, 0, None, 0, ctypes.byref(returned), None):
            raise ctypes.WinError()
        out.seek(0, 2)
        out.write(b"junk" + PADDING.to_bytes(4, "little"))
        end = out.tell() + PADDING
        out.seek(end - 1)
        out.write(b"\0")
        out.seek(4)
        out.write((end - 8).to_bytes(4, "little"))


def play(exe: str, data_dir: Path, dll: Path, core_settings: str) -> tuple[list[str], str]:
    """用這些設定播一次，回傳（退回一般讀檔的日誌, 問題）。"""
    tools.fresh_dir(data_dir)
    tools.install_trusted(data_dir, PLUGIN_ID, dll)
    tools.select_output(data_dir, PLUGIN_ID)
    settings = data_dir / "settings.ini"
    settings.write_text(settings.read_text(encoding="utf-8").replace(
        "[core]\n", "[core]\n" + core_settings), encoding="utf-8")
    wav = tools.make_wav(data_dir / "test.wav", 1)
    pad(wav)
    marker = data_dir / "plugins" / "crash-playing.json"
    app, problem = tools.start_and_play(exe, data_dir, PLUGIN_ID, wav,
                                        creationflags=subprocess.NORMAL_PRIORITY_CLASS)
    if problem:
        return [], problem
    try:
        if not tools.wait_until(marker.exists, 30):
            return [], "一直沒有開始播放"
        if not tools.wait_until(lambda: not marker.exists(), 60):
            return [], "音檔一直沒有播完"
        # 日誌由另一條執行緒照順序寫檔（T-259）：播完才記的這行在檔案裡，前面的就都寫好了
        if not tools.wait_until(lambda: CLOSED_LINE in tools.log_text(data_dir), 30):
            return [], f"日誌裡一直沒有「{CLOSED_LINE}」"
    finally:
        tools.stop(app)
        wav.unlink(missing_ok=True)
    return [line for line in tools.log_text(data_dir).splitlines() if FALLBACK_LINE in line], ""


def main() -> int:
    exe, data_dir, dll = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    problems = []
    for name, core_settings, expected in (
            ("設定關著", "memoryPlaybackLimitMiB=512\n", 0),
            ("打開、上限 512 MiB", "memoryPlayback=true\nmemoryPlaybackLimitMiB=512\n", 1),
            ("總開關打開、上限 512 MiB", "lowInterference=true\nmemoryPlaybackLimitMiB=512\n", 1)):
        lines, problem = play(exe, data_dir, dll, core_settings)
        print(f"{name}：", lines, problem)
        if problem:
            problems.append(f"{name}：{problem}")
        elif len(lines) != expected or any("test.wav" not in line or "大於上限" not in line
                                           for line in lines):
            problems.append(f"{name}：應該有 {expected} 筆大於上限的日誌，實際 {lines}")
    return tools.finish(problems)


if __name__ == "__main__":
    sys.exit(main())
