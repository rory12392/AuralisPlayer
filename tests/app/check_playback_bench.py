#!/usr/bin/env python3
"""AC-32-7：主程式的 --bench-playback 與一鍵腳本 tools/run_playback_bench.py，用假的即時輸出跑短的。

用法：python check_playback_bench.py <AuralisPlayer.exe> <資料夾> <realtime_fake_plugin.dll>
1. 設定檔沒有選輸出、選的輸出不在：不播放（不能悄悄改用真的預設裝置），原因寫進 JSON，結束碼 1。
2. 一鍵腳本跑完四次（各 3 秒、很輕的負載）：四份 JSON 的內容對、判定通過、沒留下負載檔。
3. 一鍵腳本播放到一半被強制結束：主程式與負載都不在了、負載檔也刪了。
"""
from __future__ import annotations

import json
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tests" / "core" / "plugins"))
import app_plugin_tools as tools  # noqa: E402

SECONDS = 3
ITEMS = ("memoryPlayback", "deferBackground", "powerThrottlingOff", "preventSleep", "raisePriority")


def check_refusals(exe: str, folder: Path) -> list[str]:
    problems = []
    for name, core, expected in (
            ("沒有選輸出", "", "設定檔沒有選輸出裝置"),
            ("選的輸出不在", "outputBackend=NoSuchOutput\noutputDevice=x\n", "設定檔的輸出不在")):
        data_dir = folder / "refused"
        tools.fresh_dir(data_dir)
        (data_dir / "settings.ini").write_text(
            f"[core]\n{core}\n[modules]\nLYR\\enabled=false\nSMTC\\enabled=false\n", encoding="utf-8")
        wav = tools.make_wav(data_dir / "test.wav", 1)
        out = data_dir / "result.json"
        done = subprocess.run([exe, "--bench-playback", "1", "--out", str(out), "--data-dir",
                               str(data_dir), str(wav)], capture_output=True, timeout=120)
        report = json.loads(out.read_text(encoding="utf-8")) if out.is_file() else {}
        errors = " ".join(report.get("errors", ["沒有寫出 JSON"]))
        if done.returncode != 1 or expected not in errors or report.get("samples") != 0:
            problems.append(f"{name}：結束碼 {done.returncode}、{errors}、取樣 {report.get('samples')}")
    return problems


def bench_command(exe: str, out: Path, dll: str, *extra: str) -> list[str]:
    return [sys.executable, str(ROOT / "tools" / "run_playback_bench.py"), "--exe", exe, "--out", str(out),
            "--fake-output", dll, "--warmup", "0.5", "--start-timeout", "60", "--cpu-workers", "1",
            "--disk-mib", "32", *extra]


def check_run(name: str, run: dict) -> list[str]:
    on, dsd = name.startswith("on"), name.endswith("dsd128")
    output = run["output"]
    expected = {
        "沒有錯誤": run["errors"] == [],
        "播滿": run["playedMs"] >= SECONDS * 1000,
        "每秒取樣": run["samples"] >= SECONDS - 1,
        "五項的設定": all(run["lowInterference"][key] is on for key in ITEMS),
        "五項生效的秒數": all(run["active"][key]["samples"] == (run["samples"] if on else 0) for key in ITEMS),
        "輸出是假裝置": output["backend"] == "FakeRealtime",
        "音源格式": (output["source"]["dsdRate"], output["source"]["rate"]) == ((5644800, 0) if dsd else (0, 96000)),
        "裝置格式": output["device"]["rate"] == (352800 if dsd else 96000),
        "DSD 路線": output["dsdRoute"] == ("dop" if dsd else ""),
        "緩衝": run["bufferFullMs"] > 0 and run["deviceBufferMs"] >= -1,
        "CPU": 0 < run["cpuPercent"] <= 100,
        "重畫次數": run["framesPerSecond"]["highest"] >= run["framesPerSecond"]["average"] >= 0,
        "負載": run["load"]["finished"]["interrupted"] and run["load"]["finished"]["complete"]
               and run["load"]["finished"]["filesRemoved"],
        "commit": bool(run["commit"]),
    }
    return [f"{name}：{what}不對：{json.dumps(run, ensure_ascii=False)}" for what, ok in expected.items() if not ok]


def check_four_runs(exe: str, out: Path, dll: str) -> list[str]:
    shutil.rmtree(out, ignore_errors=True)
    done = subprocess.run(bench_command(exe, out, dll, "--seconds", str(SECONDS)), capture_output=True, timeout=400)
    print(done.stdout.decode("utf-8", errors="replace"), done.stderr.decode("utf-8", errors="replace"))
    problems = [] if done.returncode == 0 else [f"一鍵腳本的結束碼是 {done.returncode}"]
    for name in ("on-flac96", "off-flac96", "on-dsd128", "off-dsd128"):
        path = out / f"{name}.json"
        if path.is_file():
            problems += check_run(name, json.loads(path.read_text(encoding="utf-8")))
        else:
            problems.append(f"{name}：沒有結果")
    if list((out / "load").iterdir()):
        problems.append("留下負載檔")
    return problems


def released(folder: Path) -> bool:
    """主程式開著時資料夾裡的檔案被它用著，改不了名。"""
    moved = folder.with_name(folder.name + "-moved")
    try:
        folder.rename(moved)
    except OSError:
        return False
    moved.rename(folder)
    return True


def check_killed(exe: str, out: Path, dll: str) -> list[str]:
    shutil.rmtree(out, ignore_errors=True)
    data_dir = out / "data-on-flac96"
    runner = subprocess.Popen(bench_command(exe, out, dll, "--seconds", str(SECONDS), "--only", "on-flac96"),
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        playing = tools.wait_until(lambda: bool(tools.selected_outputs(data_dir)), 120)
        time.sleep(0.5)
        held = not released(data_dir)
    finally:
        tools.stop(runner)
    problems = [] if playing and held else [f"主程式沒有跑起來（{playing}、{held}），測不到強制結束"]
    if not tools.wait_until(lambda: released(data_dir), 60):
        problems.append("一鍵腳本被強制結束後，主程式還在")
    if not tools.wait_until(lambda: not list((out / "load").iterdir()), 60):
        problems.append("一鍵腳本被強制結束後，負載檔還在")
    return problems


def main() -> int:
    exe, folder, dll = sys.argv[1], Path(sys.argv[2]).resolve(), sys.argv[3]
    folder.mkdir(parents=True, exist_ok=True)
    problems = check_refusals(exe, folder)
    problems += check_four_runs(exe, folder / "four", dll)
    problems += check_killed(exe, folder / "killed", dll)
    return tools.finish(problems)


if __name__ == "__main__":
    sys.exit(main())
