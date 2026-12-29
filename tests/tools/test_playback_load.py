#!/usr/bin/env python3
"""AC-32-7：負載腳本（tools/playback_load.py）不論怎麼結束都不留下行程與檔案，也不寫到別的地方。

用法：python test_playback_load.py <.localdata 底下的暫存資料夾>
只用 1 個 CPU 工作與幾 MiB 的檔案：這裡驗證清理與參數，不是要讓電腦變忙。
"""
from __future__ import annotations

import ctypes
import json
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
SCRIPT = ROOT / "tools" / "playback_load.py"
TMP = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else ROOT / ".localdata" / "tmp" / "playback-load"
SMALL = ["--cpu-workers", "1", "--disk-workers", "2", "--disk-mib", "8"]


def alive(pid: int) -> bool:
    kernel32 = ctypes.windll.kernel32
    kernel32.OpenProcess.restype = ctypes.c_void_p
    handle = kernel32.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
    if not handle:
        return False
    waiting = kernel32.WaitForSingleObject(ctypes.c_void_p(handle), 0) != 0
    kernel32.CloseHandle(ctypes.c_void_p(handle))
    return waiting


def wait_until(done, seconds: float) -> bool:
    deadline = time.monotonic() + seconds
    while not done() and time.monotonic() < deadline:
        time.sleep(0.1)
    return done()


class PlaybackLoad(unittest.TestCase):
    def setUp(self) -> None:
        self.dir = TMP / self._testMethodName
        shutil.rmtree(self.dir, ignore_errors=True)
        self.dir.mkdir(parents=True)
        self.addCleanup(shutil.rmtree, self.dir, True)

    def start(self, *extra: str) -> tuple[subprocess.Popen, dict]:
        """啟動負載，等到磁碟工作真的在寫。"""
        process = subprocess.Popen(
            [sys.executable, str(SCRIPT), "--dir", str(self.dir), "--seconds", "120", *SMALL, *extra],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
        self.addCleanup(self.end, process)
        started = json.loads(process.stdout.readline())
        self.assertEqual(started["event"], "started")
        self.assertTrue(wait_until(lambda: len(list(self.dir.rglob("disk-*.bin"))) == 2, 30))
        return process, started

    @staticmethod
    def end(process: subprocess.Popen) -> None:
        if process.poll() is None:
            process.kill()
        process.communicate()

    def run_script(self, *arguments: str) -> subprocess.CompletedProcess:
        return subprocess.run([sys.executable, str(SCRIPT), *arguments], capture_output=True, timeout=90)

    def assert_clean(self, started: dict) -> None:
        self.assertTrue(wait_until(lambda: not any(map(alive, started["workers"])), 30), "留下行程")
        self.assertEqual(list(self.dir.iterdir()), [], "留下檔案")

    def finish(self, process: subprocess.Popen, started: dict) -> dict:
        self.assertEqual(process.wait(60), 0)
        finished = json.loads(process.stdout.readline())
        self.assertEqual(finished["event"], "finished")
        self.assertTrue(finished["filesRemoved"])
        self.assert_clean(started)
        return finished

    def test_normal_end_reports_work_and_cleans_up(self) -> None:
        done = self.run_script("--dir", str(self.dir), "--seconds", "3", *SMALL)
        self.assertEqual(done.returncode, 0, done.stderr)
        started, finished = map(json.loads, done.stdout.splitlines())
        self.assertFalse(finished["interrupted"])
        self.assertGreater(finished["cpuSeconds"], 0.5)
        self.assertGreaterEqual(finished["writtenMiB"], 4)
        self.assertGreater(finished["fsyncs"], 0)
        self.assert_clean(started)

    def test_ctrl_break_cleans_up(self) -> None:
        # 測試不能對自己的主控台送 Ctrl+C；Ctrl+Break 走同一個處理函式
        process, started = self.start()
        process.send_signal(signal.CTRL_BREAK_EVENT)
        self.assertTrue(self.finish(process, started)["interrupted"])

    def test_stdin_closed_cleans_up(self) -> None:
        process, started = self.start("--stop-on-eof")
        process.stdin.close()
        self.assertTrue(self.finish(process, started)["interrupted"])
        process.stdin = None  # communicate() 不再碰它

    def test_killed_main_process_cleans_up(self) -> None:
        process, started = self.start()
        process.kill()
        self.assert_clean(started)

    def test_leftovers_removed_next_time(self) -> None:
        # 連子行程也一起被結束時檔案會留著：下次執行清掉，別的資料夾不動
        left = self.dir / "playback-load-1"
        left.mkdir()
        (left / "owner.lock").touch()
        (left / "disk-0.bin").write_bytes(b"x" * 4096)
        other = self.dir / "other"
        other.mkdir()
        done = self.run_script("--dir", str(self.dir), "--seconds", "1", "--cpu-workers", "1",
                               "--disk-workers", "0")
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertEqual(json.loads(done.stdout.splitlines()[0])["cleaned"], ["playback-load-1"])
        self.assertEqual(list(self.dir.iterdir()), [other])

    def test_running_load_is_not_a_leftover(self) -> None:
        process, started = self.start("--stop-on-eof")
        done = self.run_script("--dir", str(self.dir), "--seconds", "1", "--cpu-workers", "1",
                               "--disk-workers", "0")
        self.assertEqual(json.loads(done.stdout.splitlines()[0])["cleaned"], [])
        self.assertEqual(len(list(self.dir.rglob("disk-*.bin"))), 2)
        process.stdin.close()
        self.finish(process, started)
        process.stdin = None

    def test_disk_mib_is_the_total(self) -> None:
        process, started = self.start("--stop-on-eof")
        time.sleep(3)
        total = sum(path.stat().st_size for path in self.dir.rglob("disk-*.bin"))
        self.assertLessEqual(total, 8 << 20)
        process.stdin.close()
        self.finish(process, started)
        process.stdin = None

    def test_evict_reports_speeds(self) -> None:
        audio = self.dir / "audio.bin"
        audio.write_bytes(bytes(8 << 20))
        done = self.run_script("--dir", str(self.dir), "--seconds", "1", "--cpu-workers", "1",
                               "--disk-workers", "0", "--evict", str(audio))
        evicted = json.loads(done.stdout.splitlines()[0])["evicted"][0]
        self.assertEqual(evicted["file"], "audio.bin")
        self.assertGreater(evicted["firstMiBps"], 0)
        # 清不清得掉要看系統，這裡只確認判斷和量到的速度一致
        self.assertEqual(evicted["evicted"], evicted["firstMiBps"] * 3 < evicted["cachedMiBps"])

    def test_dir_outside_localdata_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as outside:
            for folder in (outside, str(ROOT / ".localdata" / ".." / "x")):
                done = self.run_script("--dir", folder, "--seconds", "1", *SMALL)
                self.assertEqual(done.returncode, 2, folder)
                self.assertIn(".localdata", done.stderr.decode("utf-8"))
            self.assertEqual(list(Path(outside).iterdir()), [])
            audio = Path(outside) / "song.flac"
            audio.write_bytes(b"x")
            done = self.run_script("--dir", str(self.dir), "--evict", str(audio), *SMALL)
            self.assertEqual(done.returncode, 2)

    def test_not_enough_space_is_refused(self) -> None:
        free = shutil.disk_usage(self.dir).free >> 20
        done = self.run_script("--dir", str(self.dir), "--seconds", "1", "--cpu-workers", "1",
                               "--disk-mib", str(free - 10 * 1024))
        self.assertEqual(done.returncode, 2)
        self.assertIn("20 GiB", done.stderr.decode("utf-8"))
        self.assertEqual(list(self.dir.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
