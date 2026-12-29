#!/usr/bin/env python3
"""AC-32-7 的一鍵量測：FLAC 96 kHz 與 DSD128 各在低干擾模式開與關播放一次，同時跑 CPU 與磁碟負載。

先看有哪些裝置（只讀系統的登記，不開裝置）：
    python tools/run_playback_bench.py --list-devices
正式量測（4 次各 30 分鐘，全程一半的 CPU 跑滿、硬碟忙碌、獨占那個裝置）：
    python tools/run_playback_bench.py --exe <AuralisPlayer.exe> --device <裝置 id> --out <.localdata 底下的資料夾>
只試流程、不碰真的裝置：
    python tools/run_playback_bench.py --exe … --fake-output <realtime_fake_plugin.dll> --seconds 20 --out …

每次的順序：寫好自己的設定 → 清出音檔的快取並啟動負載 → 等 --warmup 秒 → 播放 → 收 JSON → 停負載。
最後呼叫 playback_bench_report.py 印對照表。AuralisPlayer.exe 要是開發建置，測試檔由同一個建置的
auralis_playback_bench_signals 產生，放 .localdata/testcopy/low-interference/，下次同樣長度的直接用。

中斷（Ctrl+C）時停掉自己啟動的主程式與負載、刪掉負載檔；這支腳本被強制結束時，主程式跟著結束，
負載自己停下並刪檔。只用標準函式庫。
"""
from __future__ import annotations

import argparse
import ctypes
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
import winreg
from ctypes import wintypes
from pathlib import Path

import playback_bench_report as bench_report
from playback_load import in_localdata

ROOT = Path(__file__).resolve().parent.parent
SIGNALS = ROOT / ".localdata" / "testcopy" / "low-interference"
FILES = {"flac96": "flac96.flac", "dsd128": "dsd128.dsf"}
FAKE_PLUGIN = "FakeRealtime"  # tests/app/realtime_fake_plugin.cpp
ITEM_KEYS = ("memoryPlayback", "deferBackground", "powerThrottlingOff", "preventSleep", "raisePriority")
MEMORY_LIMIT_MIB = 4096
"""31 分鐘的 DSD128 約 2.5 GB，超過預設上限 2,048 MiB 會退回一般讀檔，五項就不是全程生效。"""


class BenchError(Exception):
    pass


class KillOnClose:
    """這支腳本結束（含被強制結束）時，裡面的行程跟著結束。"""

    def __init__(self) -> None:
        class Limits(ctypes.Structure):  # JOBOBJECT_EXTENDED_LIMIT_INFORMATION
            _fields_ = [("times", ctypes.c_longlong * 2), ("flags", wintypes.DWORD),
                        ("rest", ctypes.c_size_t * 15)]
        self.kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        self.kernel32.CreateJobObjectW.restype = wintypes.HANDLE
        self.kernel32.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int,
                                                          wintypes.LPVOID, wintypes.DWORD]
        self.kernel32.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
        self.job = self.kernel32.CreateJobObjectW(None, None)
        limits = Limits(flags=0x2000)  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        if not self.kernel32.SetInformationJobObject(self.job, 9, ctypes.byref(limits),
                                                     ctypes.sizeof(limits)):
            raise ctypes.WinError(ctypes.get_last_error())

    def add(self, process: subprocess.Popen) -> None:
        if not self.kernel32.AssignProcessToJobObject(self.job, int(process._handle)):
            raise ctypes.WinError(ctypes.get_last_error())


# ---- 裝置 ----

def active_devices() -> list[tuple[str, str]]:
    """使用中的輸出裝置（id, 名稱），從登錄檔讀，不開裝置。id 和主程式記在設定檔的相同。"""
    base = r"SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render"
    found = []
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, base) as root:
        for index in range(winreg.QueryInfoKey(root)[0]):
            guid = winreg.EnumKey(root, index)
            with winreg.OpenKey(root, guid) as device:
                if winreg.QueryValueEx(device, "DeviceState")[0] != 1:  # DEVICE_STATE_ACTIVE
                    continue
                with winreg.OpenKey(device, "Properties") as properties:
                    names = []
                    for key in ("{a45c254e-df1c-4efd-8020-67d146a850e0},2",
                                "{b3f8fa53-0004-438e-9003-51a46e139bfc},6"):
                        try:
                            names.append(str(winreg.QueryValueEx(properties, key)[0]))
                        except OSError:
                            pass
            name = f"{names[0]} ({names[1]})" if len(names) == 2 else "".join(names)
            found.append(("{0.0.0.00000000}." + guid.lower(), name))
    return found


def quoted(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def write_data_dir(data_dir: Path, low_interference: bool, output: dict, fake: Path | None) -> None:
    shutil.rmtree(data_dir, ignore_errors=True)
    data_dir.mkdir(parents=True)
    if fake is not None:
        sys.path.insert(0, str(ROOT / "tests" / "core" / "plugins"))
        import app_plugin_tools
        app_plugin_tools.install_trusted(data_dir, FAKE_PLUGIN, fake)
    value = "true" if low_interference else "false"
    lines = ["[core]", f"outputBackend={quoted(output['backend'])}",
             f"outputDevice={quoted(output['id'])}", f"outputDeviceName={quoted(output['name'])}",
             f"lowInterference={value}", *(f"{key}={value}" for key in ITEM_KEYS),
             f"memoryPlaybackLimitMiB={MEMORY_LIMIT_MIB}", "",
             # 歌詞會連線找歌詞；系統媒體控制會佔用使用者的媒體鍵
             "[modules]", "LYR\\enabled=false", "SMTC\\enabled=false", ""]
    (data_dir / "settings.ini").write_text("\n".join(lines), encoding="utf-8")


# ---- 執行 ----

def app_environment(exe: Path) -> dict[str, str]:
    """建置資料夾裡的主程式要找得到 Qt 的 DLL。"""
    env = dict(os.environ)
    for folder in exe.parents:
        cache = folder / "CMakeCache.txt"
        if cache.is_file():
            found = re.search(r"^Qt6_DIR:PATH=(.+)$", cache.read_text(encoding="utf-8", errors="replace"),
                              re.MULTILINE)
            if found:
                env["PATH"] = str(Path(found[1]).parents[2] / "bin") + os.pathsep + env["PATH"]
            break
    return env


def prepare_signals(exe: Path, seconds: int, env: dict[str, str], job: KillOnClose) -> Path:
    folder = SIGNALS / f"{seconds}s"
    if all((folder / name).is_file() for name in FILES.values()):
        return folder
    maker_exe = exe.with_name("auralis_playback_bench_signals.exe")
    if not maker_exe.is_file():
        raise BenchError(f"沒有測試檔，也沒有產生程式（要先建置）：{maker_exe}")
    print(f"產生 {seconds} 秒的測試檔：{folder}", flush=True)
    partial = SIGNALS / f"{seconds}s.partial"  # 做完才改名，中斷時不會留下看起來完整的檔案
    shutil.rmtree(partial, ignore_errors=True)
    maker = subprocess.Popen([str(maker_exe), str(partial), str(seconds)], env=env)
    try:
        job.add(maker)
        if maker.wait() != 0:
            raise BenchError("測試檔產生失敗")
        partial.rename(folder)
    finally:
        stop_process(maker)
        shutil.rmtree(partial, ignore_errors=True)
    return folder


def stop_process(process: subprocess.Popen) -> None:
    if process.poll() is None:
        process.kill()
    process.wait()


class Load:
    """負載腳本：關掉它的標準輸入就會停、刪檔、印出結果。"""

    def __init__(self, args, folder: Path, audio: Path, seconds: float) -> None:
        command = [sys.executable, str(ROOT / "tools" / "playback_load.py"), "--dir", str(folder),
                   "--seconds", str(seconds), "--cpu-workers", str(args.cpu_workers),
                   "--disk-workers", str(args.disk_workers), "--disk-mib", str(args.disk_mib),
                   "--evict", str(audio), "--stop-on-eof"]
        # 自己一個群組：Ctrl+C 只送到這支腳本，由這裡決定停的順序
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
        self.result: dict = {}

    def wait_started(self) -> None:
        self.keep(self.process.stdout.readline())
        if "started" not in self.result:
            raise BenchError("負載沒有啟動")

    def keep(self, line: bytes) -> None:
        if line:
            event = json.loads(line)
            self.result[event["event"]] = event

    def stop(self) -> None:
        self.process.stdin.close()
        for line in self.process.stdout:
            self.keep(line)
        self.process.wait()


def run_once(args, name: str, audio: Path, output: dict, env: dict[str, str], job: KillOnClose) -> None:
    mode = name.split("-")[0]
    data_dir = args.out / f"data-{name}"
    result = args.out / f"{name}.json"
    result.unlink(missing_ok=True)
    write_data_dir(data_dir, mode == "on", output, args.fake_output)
    limit = args.seconds + args.start_timeout
    load = Load(args, args.out / "load", audio, args.warmup + limit + 30)
    app = None
    try:
        load.wait_started()
        time.sleep(args.warmup)
        command = [str(args.exe), "--bench-playback", str(args.seconds), "--out", str(result),
                   "--data-dir", str(data_dir), str(audio)]
        app = subprocess.Popen(command, env=env)
        job.add(app)
        try:
            app.wait(limit)
        except subprocess.TimeoutExpired:
            raise BenchError(f"{name}：{limit:.0f} 秒內沒有播完") from None
    finally:
        if app is not None:
            stop_process(app)
        load.stop()
    if not result.is_file():
        raise BenchError(f"{name}：主程式沒有寫出結果（結束碼 {app.returncode}）")
    report = json.loads(result.read_text(encoding="utf-8"))
    report |= {"commit": args.commit, "load": load.result}
    result.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")


def current_commit() -> str:
    def git(*command: str) -> str:
        return subprocess.run(["git", "-C", str(ROOT), *command], capture_output=True, text=True,
                              encoding="utf-8").stdout.strip()
    return git("rev-parse", "--short", "HEAD") + ("＋未提交的修改" if git("status", "--porcelain") else "")


def chosen_output(args, parser: argparse.ArgumentParser) -> dict:
    if args.fake_output:
        return {"backend": FAKE_PLUGIN, "id": "fake", "name": "假的即時裝置（不出聲音）"}
    names = dict(active_devices())
    if args.device not in names and args.backend.startswith("WASAPI"):
        parser.error("--device 要是使用中的裝置 id（先用 --list-devices 看）")
    return {"backend": args.backend, "id": args.device, "name": names.get(args.device, args.device)}


def parse_arguments() -> tuple[argparse.Namespace, dict]:
    parser = argparse.ArgumentParser(description="低干擾模式開與關的播放量測（AC-32-7）")
    parser.add_argument("--list-devices", action="store_true", help="列出使用中的輸出裝置後結束")
    parser.add_argument("--exe", type=Path, help="開發建置的 AuralisPlayer.exe")
    parser.add_argument("--out", type=Path, help="結果與暫存的資料夾，要在 .localdata 底下")
    parser.add_argument("--device", help="輸出裝置 id；會獨占它並播放很小聲的測試音")
    parser.add_argument("--backend", default="WASAPI 獨占", help="輸出路徑的名稱")
    parser.add_argument("--fake-output", type=Path, metavar="DLL", help="改用假的輸出，不碰真的裝置")
    parser.add_argument("--seconds", type=int, default=1800, help="每次播放幾秒（預設 1800）")
    parser.add_argument("--warmup", type=float, default=10, help="負載啟動後等幾秒才播放")
    parser.add_argument("--start-timeout", type=float, default=900,
                        help="開始播放前最多等幾秒：在負載下把整首讀進記憶體要好幾分鐘")
    parser.add_argument("--cpu-workers", type=int, default=max(1, os.cpu_count() // 2),
                        help="負載吃滿幾個邏輯處理器（預設一半）")
    parser.add_argument("--disk-workers", type=int, default=2)
    parser.add_argument("--disk-mib", type=int, default=4096)
    parser.add_argument("--only", action="append", choices=[bench_report.run_name(*r) for r in bench_report.RUNS],
                        help="只跑這一次（可多次；其他的沿用資料夾裡的結果）")
    args = parser.parse_args()
    if args.list_devices:
        return args, {}
    if not args.exe or not args.exe.is_file() or not args.out:
        parser.error("要有 --exe <AuralisPlayer.exe> 與 --out <資料夾>")
    if bool(args.device) == bool(args.fake_output):
        parser.error("要指定 --device <裝置 id> 或 --fake-output <DLL> 其中一個")
    if args.seconds <= 0:
        parser.error("--seconds 要大於 0")
    if not in_localdata(args.out):
        parser.error(f"--out 要在 .localdata 底下：{args.out}")
    args.exe, args.out = args.exe.resolve(), args.out.resolve()
    args.commit = current_commit()
    return args, chosen_output(args, parser)


def main() -> int:
    args, output = parse_arguments()
    if args.list_devices:
        for device, name in active_devices():
            print(f"{device}  {name}")
        return 0
    names = args.only or [bench_report.run_name(*r) for r in bench_report.RUNS]
    minutes = len(names) * (args.seconds + args.warmup + 30) / 60
    print(f"輸出：{output['backend']}　{output['name']}　{output['id']}\n"
          f"{len(names)} 次，每次播放 {args.seconds} 秒，預計至少 {minutes:.0f} 分鐘"
          f"（DSD128 開始前要讀進記憶體，可能再多幾分鐘）\n"
          f"這段時間 {args.cpu_workers} 個邏輯處理器會跑滿、{args.out.anchor} 一直在讀寫、輸出裝置被獨占。Ctrl+C 可以中斷。", flush=True)
    signal.signal(signal.SIGBREAK, signal.default_int_handler)
    # 量的時候電腦不能睡著：低干擾關的那次主程式自己不會擋
    ctypes.windll.kernel32.SetThreadExecutionState(0x80000001)
    try:
        job = KillOnClose()
        env = app_environment(args.exe)
        args.out.mkdir(parents=True, exist_ok=True)
        signals = prepare_signals(args.exe, args.seconds + 60, env, job)
        for name in names:
            print(f"{time.strftime('%H:%M:%S')} 開始 {name}", flush=True)
            try:
                run_once(args, name, signals / FILES[name.split("-")[1]], output, env, job)
            except BenchError as error:
                # 其他的照跑：一次沒成功不用全部重來，最後判定會列出缺哪一次
                print(f"失敗：{error}", file=sys.stderr, flush=True)
    except BenchError as error:
        print(f"失敗：{error}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("已中斷：主程式與負載都停了", file=sys.stderr)
        return 130
    text, passed = bench_report.report(bench_report.load_runs(args.out), args.seconds)
    print(text)
    return 0 if passed else 1


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8")
    sys.exit(main())
