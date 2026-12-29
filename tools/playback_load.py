#!/usr/bin/env python3
"""AC-32-7 的負載：在另一個行程同時佔用 CPU 與硬碟，給播放量測對照低干擾模式開與關。

用法：python tools/playback_load.py --dir <.localdata 底下的資料夾> [--seconds 1900] [--cpu-workers N]
          [--disk-workers 2] [--disk-mib 4096] [--evict <音檔>]… [--stop-on-eof]

會佔用：每個 --cpu-workers 吃滿一個邏輯處理器；--dir 所在的硬碟一直在寫入與讀取，檔案總量最多 --disk-mib。
標準輸出是兩行 JSON：開始時一行（event=started，含清出快取的結果），結束時一行（event=finished，含各工作的
CPU 時間與讀寫量）。只用標準函式庫。

清理：正常結束、Ctrl+C、Ctrl+Break、--stop-on-eof 的標準輸入關閉時，停掉自己的子行程並刪掉自己的檔案。
主行程被強制結束時，子行程發現它不在就自己停、刪掉檔案；連子行程也一起被結束時檔案會留著，下次用同一個
--dir 執行時先清掉。只認自己建立的 playback-load-* 資料夾，而且還有人在用的不動。
"""
from __future__ import annotations

import argparse
import ctypes
import json
import mmap
import multiprocessing as mp
import os
import random
import shutil
import signal
import sys
import threading
import time
from ctypes import wintypes
from pathlib import Path

MIB = 1 << 20
KEEP_FREE = 20 << 30
"""寫完負載檔之後硬碟至少要剩這麼多。"""
SEGMENT = 256 * MIB
"""連續寫入這麼多就 fsync 一次，把硬碟的寫入快取塞滿。"""
SMALL_WRITES = 200
RANDOM_READ = 64 * 1024
PREFIX = "playback-load-"
LOCK_NAME = "owner.lock"

# 每個工作的統計（共用記憶體，子行程被結束也讀得到最後的值）
CPU_SECONDS, WRITTEN, READ, FSYNCS, FIELDS = 0, 1, 2, 3, 4

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                                 wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.ReadFile.argtypes = [wintypes.HANDLE, wintypes.LPVOID, wintypes.DWORD,
                              ctypes.POINTER(wintypes.DWORD), wintypes.LPVOID]
kernel32.SetFilePointerEx.argtypes = [wintypes.HANDLE, ctypes.c_longlong, wintypes.LPVOID,
                                      wintypes.DWORD]
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.GetCurrentProcess.restype = wintypes.HANDLE
kernel32.SetPriorityClass.argtypes = [wintypes.HANDLE, wintypes.DWORD]
kernel32.SetProcessInformation.argtypes = [wintypes.HANDLE, ctypes.c_int, wintypes.LPVOID,
                                           wintypes.DWORD]
kernel32.GetSystemTimes.argtypes = [ctypes.POINTER(ctypes.c_ulonglong)] * 3

GENERIC_READ = 0x80000000
SHARE_ALL = 0x7
OPEN_EXISTING = 3
FILE_FLAG_NO_BUFFERING = 0x20000000
NORMAL_PRIORITY_CLASS = 0x20
PROCESS_POWER_THROTTLING = 4
INVALID_HANDLE = ctypes.c_void_p(-1).value


class UnbufferedReader:
    """不經系統檔案快取的唯讀檔案：位置與長度都要是 4096 的倍數。"""

    def __init__(self, path: Path, block: int) -> None:
        self.handle = kernel32.CreateFileW(str(path), GENERIC_READ, SHARE_ALL, None, OPEN_EXISTING,
                                           FILE_FLAG_NO_BUFFERING, None)
        if self.handle == INVALID_HANDLE:
            raise ctypes.WinError(ctypes.get_last_error())
        self.block = block
        self.memory = mmap.mmap(-1, block)  # 對齊在分頁邊界
        self.view = (ctypes.c_char * block).from_buffer(self.memory)

    def read_at(self, offset: int) -> int:
        got = wintypes.DWORD()
        if (not kernel32.SetFilePointerEx(self.handle, offset, None, 0)
                or not kernel32.ReadFile(self.handle, self.view, self.block, ctypes.byref(got), None)):
            raise ctypes.WinError(ctypes.get_last_error())
        return got.value

    def close(self) -> None:
        kernel32.CloseHandle(self.handle)


def in_localdata(path: Path) -> bool:
    """解開連結與 .. 之後，是不是在某個 .localdata 資料夾底下（不含它本身）。"""
    return ".localdata" in [part.lower() for part in path.resolve().parts[:-1]]


# ---- 清出系統檔案快取 ----

def read_speed(path: Path, offsets: list[int], block: int) -> float:
    """照順序讀這幾段（經系統快取）的速度，MiB／秒。"""
    total = 0
    with open(path, "rb", buffering=0) as file:
        started = time.perf_counter()
        for offset in offsets:
            file.seek(offset)
            total += len(file.read(block))
        seconds = time.perf_counter() - started
    return total / MIB / max(seconds, 1e-9)


def evict(path: Path) -> dict:
    """用 FILE_FLAG_NO_BUFFERING 開一次再關掉，系統就會丟掉這個檔在快取裡的內容。

    沒有公開的方法問「在不在快取」，所以量速度：清掉後讀幾段，馬上再讀同樣幾段（這時一定在快取）。
    第一次慢很多才算真的清掉；量完再清一次，因為量的時候又讀進去了。
    """
    size = path.stat().st_size
    block = min(MIB, size)
    count = min(32, max(1, size // MIB))
    offsets = [(size - block) * i // max(1, count - 1) for i in range(count)]
    UnbufferedReader(path, 4096).close()
    first = read_speed(path, offsets, block)
    cached = read_speed(path, offsets, block)
    UnbufferedReader(path, 4096).close()
    return {"file": path.name, "firstMiBps": round(first, 1), "cachedMiBps": round(cached, 1),
            "evicted": first * 3 < cached}


# ---- 子行程 ----

class Worker:
    """子行程裡：看要不要停、記統計。"""

    def __init__(self, stop, stats, index: int) -> None:
        # Ctrl+C 會送給同一個主控台的每個行程；由主行程決定怎麼停
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        signal.signal(signal.SIGBREAK, signal.SIG_IGN)
        kernel32.SetPriorityClass(kernel32.GetCurrentProcess(), NORMAL_PRIORITY_CLASS)
        # Windows 會自動節流沒有視窗的行程、只排在省電核心上，CPU 就滿不了；這裡明確關掉
        no_throttling = (wintypes.DWORD * 3)(1, 1, 0)  # 版本、要控制執行速度、不節流
        kernel32.SetProcessInformation(kernel32.GetCurrentProcess(), PROCESS_POWER_THROTTLING,
                                       no_throttling, ctypes.sizeof(no_throttling))
        self.stop = stop
        self.stats = stats
        self.base = index * FIELDS

    def running(self) -> bool:
        self.stats[self.base + CPU_SECONDS] = time.process_time()
        return not self.stop.is_set() and mp.parent_process().is_alive()

    def add(self, field: int, amount: int) -> None:
        self.stats[self.base + field] += amount


def cpu_worker(stop, stats, index: int) -> None:
    worker = Worker(stop, stats, index)
    value = 1
    while worker.running():
        for _ in range(500_000):
            value = (value * 1103515245 + 12345) & 0x7FFFFFFF


def write_large(worker: Worker, file, size: int, small_writes: bool) -> bool:
    """連續寫滿 size，每 256 MiB fsync 一次；small_writes 時每次再隨機位置寫 4 KiB＋fsync。被要求停時 False。"""
    block = os.urandom(MIB)
    done = 0
    while done < size:
        end = min(size, done + SEGMENT)
        file.seek(done)
        while done < end:
            if not worker.running():
                return False
            file.write(block)
            done += MIB
            worker.add(WRITTEN, MIB)
        os.fsync(file.fileno())
        worker.add(FSYNCS, 1)
        for _ in range(SMALL_WRITES if small_writes else 0):
            if not worker.running():
                return False
            file.seek(random.randrange(done // 4096) * 4096)
            file.write(block[:4096])
            os.fsync(file.fileno())
            worker.add(WRITTEN, 4096)
            worker.add(FSYNCS, 1)
    return True


def sequential_worker(worker: Worker, path: Path, size: int) -> None:
    """大檔連續寫入＋fsync、隨機小寫入＋fsync，寫滿後整個讀回來，再從頭覆寫。"""
    with open(path, "w+b", buffering=0) as file:
        while write_large(worker, file, size, True):
            reader = UnbufferedReader(path, MIB)
            try:
                for offset in range(0, size, MIB):
                    if not worker.running():
                        return
                    worker.add(READ, reader.read_at(offset))
            finally:
                reader.close()


def random_read_worker(worker: Worker, path: Path, size: int) -> None:
    """先建一個大檔，之後一直在裡面隨機讀 64 KiB（不經系統快取，每次都真的讀硬碟）。"""
    with open(path, "w+b", buffering=0) as file:
        if not write_large(worker, file, size, False):
            return
    reader = UnbufferedReader(path, RANDOM_READ)
    try:
        while worker.running():
            worker.add(READ, reader.read_at(random.randrange(size // RANDOM_READ) * RANDOM_READ))
    finally:
        reader.close()


def disk_worker(stop, stats, index: int, number: int, folder: str, size: int) -> None:
    worker = Worker(stop, stats, index)
    path = Path(folder) / f"disk-{number}.bin"
    try:
        (random_read_worker if number % 2 else sequential_worker)(worker, path, size)
    finally:
        path.unlink(missing_ok=True)
        if not mp.parent_process().is_alive():
            # 主行程被強制結束：最後一個停的子行程把資料夾也刪掉
            remove_if_unused(Path(folder))


# ---- 主行程 ----

def remove_if_unused(folder: Path) -> bool:
    """主行程開著 owner.lock；刪不掉表示還有人在用，不動它。"""
    try:
        (folder / LOCK_NAME).unlink(missing_ok=True)
        shutil.rmtree(folder)
        return True
    except OSError:
        return False


def clean_leftovers(root: Path) -> list[str]:
    return [folder.name for folder in sorted(root.glob(PREFIX + "*"))
            if folder.is_dir() and remove_if_unused(folder)]


def system_times() -> tuple[int, int]:
    """（閒置, 全部）的處理器時間，整台電腦所有處理器加起來。"""
    idle, kernel, user = (ctypes.c_ulonglong() for _ in range(3))
    kernel32.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user))
    return idle.value, kernel.value + user.value  # kernel 已經包含閒置


def emit(event: str, **fields) -> None:
    print(json.dumps({"event": event, **fields}, ensure_ascii=False), flush=True)


def worker_report(process, name: str, stats, index: int) -> dict:
    base = index * FIELDS
    report = {"name": name, "pid": process.pid, "exitCode": process.exitcode,
              "cpuSeconds": round(stats[base + CPU_SECONDS], 2)}
    if name != "cpu":
        report |= {"writtenMiB": round(stats[base + WRITTEN] / MIB, 1),
                   "readMiB": round(stats[base + READ] / MIB, 1), "fsyncs": int(stats[base + FSYNCS])}
    return report


def run(args, stopping: threading.Event) -> int:
    root = args.dir.resolve()
    root.mkdir(parents=True, exist_ok=True)
    cleaned = clean_leftovers(root)
    if cleaned:
        print(f"清掉上次留下的：{'、'.join(cleaned)}", file=sys.stderr)
    needed = args.disk_mib * MIB if args.disk_workers else 0
    free = shutil.disk_usage(root).free
    if free - needed < KEEP_FREE:
        print(f"硬碟空間不夠：剩 {free / (1 << 30):.1f} GiB，寫完負載檔要還剩 20 GiB", file=sys.stderr)
        return 2
    evicted = [evict(path) for path in args.evict]

    folder = root / f"{PREFIX}{os.getpid()}"
    folder.mkdir()
    lock = open(folder / LOCK_NAME, "wb")
    stop = mp.Event()
    count = args.cpu_workers + args.disk_workers
    stats = mp.Array("d", max(1, count) * FIELDS, lock=False)
    jobs = []
    try:
        size = needed // max(1, args.disk_workers) // MIB * MIB
        for index in range(count):
            number = index - args.cpu_workers
            if number < 0:
                jobs.append(("cpu", mp.Process(target=cpu_worker, args=(stop, stats, index))))
            else:
                jobs.append(("randomRead" if number % 2 else "sequentialWrite", mp.Process(
                    target=disk_worker, args=(stop, stats, index, number, str(folder), size))))
        launched = time.monotonic()
        for _, process in jobs:
            if stopping.is_set():
                break
            process.start()
        # 子行程要好幾秒才載入完（硬碟忙的時候更久）：全部真的在跑了才算開始，之後的等待才有意義
        while (not stopping.wait(0.05) and time.monotonic() - launched < 120
               and any(stats[i * FIELDS + CPU_SECONDS] == 0 for i in range(count))
               and all(p.exitcode is None for _, p in jobs)):
            pass
        started = time.monotonic()
        idle, total = system_times()
        emit("started", time=time.time(), pid=os.getpid(), workers=[p.pid for _, p in jobs],
             startupSeconds=round(started - launched, 1), evicted=evicted, cleaned=cleaned)
        failed = False
        while not stopping.wait(0.2) and time.monotonic() - started < args.seconds:
            if any(p.exitcode is not None for _, p in jobs):
                print("有工作提早結束，負載不完整", file=sys.stderr)
                failed = True
                break
        elapsed = time.monotonic() - started
        idle_after, total_after = system_times()
        ended = time.time()
    finally:
        stop.set()
        for _, process in jobs:
            if process.pid is not None:
                process.join(60)  # 正在 fsync 的要等硬碟
                if process.is_alive():
                    process.terminate()
                    process.join()
        lock.close()
        removed = remove_if_unused(folder)
    reports = [worker_report(p, name, stats, i) for i, (name, p) in enumerate(jobs)
               if p.pid is not None]
    emit("finished", time=ended, seconds=round(elapsed, 1), interrupted=stopping.is_set(),
         complete=not failed, filesRemoved=removed,
         systemCpuPercent=round(100 * (1 - (idle_after - idle) / max(1, total_after - total)), 1),
         cpuSeconds=round(sum(r["cpuSeconds"] for r in reports), 1),
         writtenMiB=round(sum(r.get("writtenMiB", 0) for r in reports), 1),
         readMiB=round(sum(r.get("readMiB", 0) for r in reports), 1),
         fsyncs=sum(r.get("fsyncs", 0) for r in reports), workers=reports)
    if not removed:
        print(f"負載檔刪不掉，下次執行會再清：{folder}", file=sys.stderr)
    return 1 if failed or not removed else 0


def stop_on_eof(stopping: threading.Event) -> None:
    """標準輸入關閉時停止。管道換到子行程繼承不到的代號再等：子行程啟動時會查自己的標準輸入，
    要是同一個管道，會卡在這裡正在等的讀取後面。"""
    pipe = os.dup(0)
    empty = os.open(os.devnull, os.O_RDONLY)
    os.dup2(empty, 0)
    os.close(empty)

    def wait() -> None:
        while os.read(pipe, 1024):
            pass
        stopping.set()

    threading.Thread(target=wait, daemon=True).start()


def main() -> int:
    parser = argparse.ArgumentParser(description="播放量測用的 CPU 與磁碟負載（AC-32-7）")
    parser.add_argument("--dir", type=Path, required=True, help="負載檔的資料夾，要在 .localdata 底下")
    parser.add_argument("--seconds", type=float, default=1900)
    parser.add_argument("--cpu-workers", type=int, default=max(1, os.cpu_count() // 2),
                        help="吃滿幾個邏輯處理器（預設一半）")
    parser.add_argument("--disk-workers", type=int, default=2)
    parser.add_argument("--disk-mib", type=int, default=4096, help="全部負載檔加起來的上限")
    parser.add_argument("--evict", type=Path, action="append", default=[],
                        help="開始前把這個音檔清出系統檔案快取（可多次；要在 .localdata 底下）")
    parser.add_argument("--stop-on-eof", action="store_true", help="標準輸入關閉時停止（給一鍵腳本用）")
    args = parser.parse_args()
    if not in_localdata(args.dir):
        parser.error(f"--dir 要在 .localdata 底下：{args.dir}")
    for path in args.evict:
        if not in_localdata(path) or not path.is_file() or path.stat().st_size == 0:
            parser.error(f"--evict 要是 .localdata 底下的檔案：{path}")
    if args.seconds <= 0 or args.cpu_workers < 0 or args.disk_workers < 0:
        parser.error("--seconds 要大於 0，工作數不能是負的")
    if args.disk_workers and args.disk_mib < args.disk_workers:
        parser.error("--disk-mib 至少每個磁碟工作 1 MiB")

    stopping = threading.Event()
    for name in (signal.SIGINT, signal.SIGBREAK, signal.SIGTERM):
        signal.signal(name, lambda *_: stopping.set())
    if args.stop_on_eof:
        stop_on_eof(stopping)
    return run(args, stopping)


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8")
    sys.exit(main())
