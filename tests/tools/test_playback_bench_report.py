#!/usr/bin/env python3
"""AC-32-7：四次量測的判定（tools/playback_bench_report.py），每一種不通過各一項。"""
from __future__ import annotations

import copy
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent / "tools"))
import playback_bench_report as bench  # noqa: E402

FORMATS = {
    "flac96": ({"rate": 96000, "bits": 24, "dsdRate": 0}, {"rate": 96000, "bits": 24, "dsdRate": 0}, ""),
    "dsd128": ({"rate": 0, "bits": 1, "dsdRate": 5644800}, {"rate": 352800, "bits": 24, "dsdRate": 0}, "dop"),
}


def good_run(mode: str, track: str) -> dict:
    on = mode == "on"
    source, device, route = copy.deepcopy(FORMATS[track])
    return {
        "time": "2026-01-01T00:00:00", "build": "最佳化", "cpu": "CPU", "logicalProcessors": 8,
        "platform": "windows", "commit": "abc1234", "errors": [], "samples": 1800, "startMs": 500,
        "output": {"backend": "B", "deviceId": "D", "deviceName": "N", "source": source,
                   "device": device, "dsdRoute": route},
        "lowInterference": dict.fromkeys(bench.ITEMS, on),
        "active": {key: {"samples": 1800 if on else 0, "seconds": 1800.0 if on else 0.0}
                   for key in bench.ITEMS},
        "memoryFallback": "", "underruns": 0, "bufferLowestMs": 400.0, "bufferFullMs": 1000.0,
        "deviceBufferMs": 100.0, "playedMs": 1_800_100, "cpuPercent": 0.5,
        "framesPerSecond": {"average": 20.0, "highest": 31.0},
        "load": {"started": {"evicted": [{"evicted": True}]},
                 "finished": {"interrupted": True, "complete": True, "cpuSeconds": 9000.0,
                              "writtenMiB": 9000.0, "readMiB": 100.0, "fsyncs": 50,
                              "systemCpuPercent": 99.0}},
    }


class Report(unittest.TestCase):
    def setUp(self) -> None:
        self.runs = {bench.run_name(*run): good_run(*run) for run in bench.RUNS}
        self.flac = self.runs["on-flac96"]
        self.dsd = self.runs["on-dsd128"]

    def check(self, passed: bool, *texts: str) -> str:
        output, result = bench.report(self.runs, 1800)
        self.assertEqual(result, passed, output)
        for text in texts:
            self.assertIn(text, output)
        self.assertIn("結果：通過" if passed else "結果：不通過", output)
        return output

    def test_all_good_passes_and_prints_the_table(self) -> None:
        output = self.check(True, "| 欠載次數 | 0 | 0 | 0 | 0 |", "DOP 352.8 kHz", "99.0")
        self.assertNotIn("提醒", output)

    def test_native_dsd_passes(self) -> None:
        self.dsd["output"] |= {"dsdRoute": "native", "device": {"rate": 0, "bits": 1, "dsdRate": 5644800}}
        self.check(True, "原生 DSD")

    def test_underrun_fails(self) -> None:
        self.flac["underruns"] = 2
        self.check(False, "不通過：on-flac96：欠載 2 次")

    def test_unknown_underruns_fail(self) -> None:
        self.flac["underruns"] = -1
        self.check(False, "欠載次數不明")

    def test_unknown_lowest_buffer_fails(self) -> None:
        self.flac["bufferLowestMs"] = -1
        self.check(False, "緩衝最低水位不明（-1），要重測")

    def test_empty_buffer_fails(self) -> None:
        self.flac["bufferLowestMs"] = 0
        self.check(False, "緩衝曾經見底")

    def test_short_playback_fails(self) -> None:
        self.flac["playedMs"] = 1_799_000
        self.check(False, "播放時間不足：1799 秒，要 1800 秒")

    def test_each_item_not_always_on_fails(self) -> None:
        for key, name in bench.ITEMS.items():
            with self.subTest(key):
                self.flac["active"][key]["samples"] = 1799
                self.check(False, f"低干擾沒有全程生效：{name} 1799/1800 秒")
                self.flac["active"][key]["samples"] = 1800

    def test_memory_fallback_reason_is_shown(self) -> None:
        self.dsd["active"]["memoryPlayback"]["samples"] = 0
        self.dsd["memoryFallback"] = "tooLarge"
        self.check(False, "記憶體播放 0/1800 秒（記憶體播放退回：tooLarge）")

    def test_no_samples_fails(self) -> None:
        self.flac["samples"] = 0
        self.check(False, "低干擾沒有全程生效")

    def test_playback_error_fails(self) -> None:
        self.flac["errors"] = ["輸出裝置出錯：被佔用"]
        self.check(False, "播放錯誤：輸出裝置出錯：被佔用")

    def test_dsd_converted_to_pcm_fails(self) -> None:
        self.dsd["output"]["dsdRoute"] = "pcm"
        self.check(False, "DSD128 變成轉 PCM")

    def test_wrong_dop_rate_fails(self) -> None:
        self.dsd["output"]["device"]["rate"] = 176400
        self.check(False, "裝置格式不對：DSD128 以 dop 送出，裝置 176400 Hz")

    def test_wrong_dsd_source_fails(self) -> None:
        self.dsd["output"]["source"]["dsdRate"] = 2822400
        self.check(False, "音源不是 DSD128")

    def test_resampled_flac_fails(self) -> None:
        self.flac["output"]["device"]["rate"] = 48000
        self.check(False, "裝置格式不對：要 96 kHz／24 位元，實際 48000 Hz")

    def test_missing_run_fails(self) -> None:
        del self.runs["off-dsd128"]
        self.check(False, "off-dsd128：沒有這一次的結果")

    def test_no_runs_fails(self) -> None:
        self.runs.clear()
        self.check(False)

    def test_missing_load_fails(self) -> None:
        del self.flac["load"]
        self.check(False, "沒有負載的紀錄")

    def test_load_that_stopped_early_fails(self) -> None:
        for key in ("interrupted", "complete"):
            with self.subTest(key):
                self.flac["load"]["finished"][key] = False
                self.check(False, "負載在播完之前就停了")
                self.flac["load"]["finished"][key] = True

    def test_load_without_effect_fails(self) -> None:
        self.flac["load"]["finished"]["writtenMiB"] = 0
        self.check(False, "負載沒有作用")

    def test_low_cpu_load_warns(self) -> None:
        self.flac["load"]["finished"]["systemCpuPercent"] = 44.0
        self.check(True, "提醒：on-flac96：整台電腦的 CPU 只有 44%，負載不夠")

    def test_different_devices_fail(self) -> None:
        self.runs["off-flac96"]["output"]["deviceId"] = "別的"
        self.check(False, "不能互相比較")

    def test_control_runs_only_warn(self) -> None:
        control = self.runs["off-flac96"]
        control |= {"underruns": 5, "bufferLowestMs": 0, "playedMs": 1000}
        control["lowInterference"]["preventSleep"] = True
        self.check(True, "提醒：off-flac96：播放時間不足", "沒有全部關閉")

    def test_shorter_requirement(self) -> None:
        self.flac["playedMs"] = 20_000
        output, passed = bench.report(self.runs, 20)
        self.assertTrue(passed, output)


if __name__ == "__main__":
    unittest.main()
