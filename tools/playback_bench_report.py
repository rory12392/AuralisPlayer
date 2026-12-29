#!/usr/bin/env python3
"""AC-32-7：讀四次播放量測的 JSON，印對照表與通過／不通過。

用法：python tools/playback_bench_report.py <資料夾> [--seconds 1800]

資料夾裡要有 run_playback_bench.py 寫的 on-flac96.json、off-flac96.json、on-dsd128.json、off-dsd128.json
（on／off 是低干擾模式開／關）。通過條件只看低干擾模式開的兩次；關的兩次是對照，異常只列成提醒。
結束碼：0 通過、1 不通過、2 參數錯。只用標準函式庫。
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

RUNS = [("on", "flac96"), ("off", "flac96"), ("on", "dsd128"), ("off", "dsd128")]
ITEMS = {"memoryPlayback": "記憶體播放", "deferBackground": "暫緩背景工作",
         "powerThrottlingOff": "關閉省電節流", "preventSleep": "防止睡眠", "raisePriority": "提高優先權"}
DSD128 = 5_644_800
MIN_CPU_PERCENT = 45  # 負載預設跑滿一半的邏輯處理器，低於這個數代表負載被系統節流了


def run_name(mode: str, track: str) -> str:
    return f"{mode}-{track}"


def format_problem(run: dict, track: str) -> str:
    """送到裝置的格式不是要量的那一種時的說明。"""
    output = run["output"]
    source, device, route = output["source"], output["device"], output["dsdRoute"]
    if track == "flac96":
        if (source["rate"], source["bits"]) != (96000, 24) or device["rate"] != 96000 or device["bits"] < 24:
            return f"裝置格式不對：要 96 kHz／24 位元，實際 {device['rate']} Hz／{device['bits']} 位元"
        return ""
    if source["dsdRate"] != DSD128:
        return f"音源不是 DSD128（{source['dsdRate']} Hz）"
    if route == "pcm":
        return "裝置格式不對：DSD128 變成轉 PCM"
    if (route, device["rate"], device["dsdRate"]) not in (("dop", DSD128 // 16, 0),
                                                          ("native", 0, DSD128)):
        return f"裝置格式不對：DSD128 以 {route or '不明的方式'} 送出，裝置 {device['rate'] or device['dsdRate']} Hz"
    return ""


def load_problem(load: dict | None) -> str:
    """負載沒有從播放開始前一路跑到播完時的說明。"""
    started, finished = (load or {}).get("started"), (load or {}).get("finished")
    if not started or not finished:
        return "沒有負載的紀錄"
    # 播完才由一鍵腳本要它停；自己先停的是時間到了或有工作出錯
    if not finished["interrupted"] or not finished["complete"]:
        return "負載在播完之前就停了"
    if not finished["cpuSeconds"] or not finished["writtenMiB"]:
        return "負載沒有作用（CPU 時間或寫入量是 0）"
    return ""


def problems_of(run: dict, track: str, seconds: float) -> list[str]:
    """低干擾模式開的那一次不通過的原因。"""
    problems = [f"播放錯誤：{error}" for error in run["errors"]]
    if run["playedMs"] < seconds * 1000:
        problems.append(f"播放時間不足：{max(0, run['playedMs']) / 1000:.0f} 秒，要 {seconds:.0f} 秒")
    if run["underruns"] != 0:
        problems.append(f"欠載 {run['underruns']} 次" if run["underruns"] > 0 else "欠載次數不明")
    if run["bufferLowestMs"] == -1:
        problems.append("緩衝最低水位不明（-1），要重測")
    elif run["bufferLowestMs"] <= 0:
        problems.append("緩衝曾經見底（最低水位 0 ms）")
    partial = [f"{name} {run['active'][key]['samples']}/{run['samples']}" for key, name in ITEMS.items()
               if run["samples"] <= 0 or run["active"][key]["samples"] < run["samples"]]
    if partial:
        reason = f"（記憶體播放退回：{run['memoryFallback']}）" if run["memoryFallback"] else ""
        problems.append(f"低干擾沒有全程生效：{'、'.join(partial)} 秒{reason}")
    problems += [text for text in (format_problem(run, track), load_problem(run.get("load"))) if text]
    return problems


def control_notes(run: dict, track: str, seconds: float) -> list[str]:
    """低干擾模式關的那一次（對照）要提醒的。"""
    notes = [f"播放錯誤：{error}" for error in run["errors"]]
    if run["playedMs"] < seconds * 1000:
        notes.append("播放時間不足")
    if any(run["lowInterference"][key] for key in ITEMS):
        notes.append("低干擾的項目沒有全部關閉，不能當對照")
    return notes + [text for text in (format_problem(run, track), load_problem(run.get("load"))) if text]


def device_text(run: dict) -> str:
    output = run["output"]
    device = output["device"]
    if device["dsdRate"]:
        return f"原生 DSD {device['dsdRate'] / 1e6:.4f} MHz"
    text = f"{device['rate'] / 1000:g} kHz／{device['bits']} 位元"
    return f"{output['dsdRoute'].upper()} {text}" if output["dsdRoute"] else text


def table(runs: dict[str, dict]) -> str:
    def load_of(run: dict, key: str):
        return ((run.get("load") or {}).get("finished") or {}).get(key, "—")

    def evicted(run: dict) -> str:
        found = ((run.get("load") or {}).get("started") or {}).get("evicted") or []
        return "、".join("是" if e["evicted"] else "沒有證實" for e in found) or "—"

    rows = [
        ("裝置格式", device_text),
        ("播放秒數", lambda r: f"{r['playedMs'] / 1000:.1f}"),
        ("欠載次數", lambda r: r["underruns"]),
        ("緩衝最低／平常 ms", lambda r: f"{r['bufferLowestMs']:g}／{r['bufferFullMs']:g}"),
        ("裝置緩衝 ms", lambda r: f"{r['deviceBufferMs']:g}"),
        ("播放行程 CPU %", lambda r: f"{r['cpuPercent']:.2f}"),
        ("每秒重畫 平均／最高", lambda r: f"{r['framesPerSecond']['average']:.1f}／"
                                          f"{r['framesPerSecond']['highest']:.1f}"),
        ("從要求到開始播放 ms", lambda r: r["startMs"]),
        *((f"{name}生效秒數", lambda r, key=key: f"{r['active'][key]['seconds']:.0f}")
          for key, name in ITEMS.items()),
        ("音檔已清出快取", evicted),
        ("整台電腦 CPU %", lambda r: load_of(r, "systemCpuPercent")),
        ("負載寫入／讀取 MiB", lambda r: f"{load_of(r, 'writtenMiB')}／{load_of(r, 'readMiB')}"),
        ("負載 fsync 次數", lambda r: load_of(r, "fsyncs")),
    ]
    names = {"on": "低干擾開", "off": "低干擾關", "flac96": "FLAC 96 kHz", "dsd128": "DSD128"}
    present = [(run_name(m, t), f"{names[t]}　{names[m]}") for m, t in RUNS if run_name(m, t) in runs]
    lines = ["| 項目 | " + " | ".join(title for _, title in present) + " |",
             "|---|" + "---|" * len(present)]
    lines += [f"| {title} | " + " | ".join(str(value(runs[key])) for key, _ in present) + " |"
              for title, value in rows]
    return "\n".join(lines)


def report(runs: dict[str, dict], seconds: float) -> tuple[str, bool]:
    """（要印的文字, 通過）。runs 的鍵是 on-flac96 這種名稱。"""
    problems, notes = [], []
    for mode, track in RUNS:
        name = run_name(mode, track)
        if name not in runs:
            problems.append(f"{name}：沒有這一次的結果")
        elif mode == "on":
            problems += [f"{name}：{text}" for text in problems_of(runs[name], track, seconds)]
        else:
            notes += [f"{name}：{text}" for text in control_notes(runs[name], track, seconds)]
    lines = []
    if runs:
        first = next(iter(runs.values()))
        same = ("build", "cpu", "commit")
        if any((r["output"]["deviceId"], *(r.get(k) for k in same))
               != (first["output"]["deviceId"], *(first.get(k) for k in same)) for r in runs.values()):
            problems.append("四次的裝置、建置或 commit 不一樣，不能互相比較")
        if first["build"] == "Debug":
            notes.append("這是 Debug 建置，CPU 使用率比最佳化建置高很多")
        for name, run in runs.items():
            busy = ((run.get("load") or {}).get("finished") or {}).get("systemCpuPercent")
            if busy is not None and busy < MIN_CPU_PERCENT:
                notes.append(f"{name}：整台電腦的 CPU 只有 {busy:g}%，負載不夠")
        lines += [f"{first['time']}　commit {first.get('commit', '不明')}　{first['build']} 建置",
                  f"{first['cpu']}（{first['logicalProcessors']} 個邏輯處理器）",
                  f"輸出：{first['output']['backend']}　{first['output']['deviceName']}　畫面：{first['platform']}",
                  "", table(runs), ""]
    lines += [f"不通過：{text}" for text in problems] + [f"提醒：{text}" for text in notes]
    lines.append(f"結果：{'不通過' if problems else '通過'}（要求播放 {seconds:g} 秒）")
    return "\n".join(lines), not problems


def load_runs(folder: Path) -> dict[str, dict]:
    runs = {}
    for mode, track in RUNS:
        path = folder / f"{run_name(mode, track)}.json"
        if path.is_file():
            runs[run_name(mode, track)] = json.loads(path.read_text(encoding="utf-8"))
    return runs


def main() -> int:
    parser = argparse.ArgumentParser(description="四次播放量測的對照表與判定（AC-32-7）")
    parser.add_argument("folder", type=Path, help="放四份 JSON 的資料夾")
    parser.add_argument("--seconds", type=float, default=1800, help="至少要播放幾秒（預設 1800）")
    args = parser.parse_args()
    if not args.folder.is_dir():
        parser.error(f"沒有這個資料夾：{args.folder}")
    text, passed = report(load_runs(args.folder), args.seconds)
    print(text)
    return 0 if passed else 1


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main())
