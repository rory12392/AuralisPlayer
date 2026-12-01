#!/usr/bin/env python3
"""T-147（AC-26-2）：開發建置的命令列離線算圖 --render。

用法：python check_offline_render.py <AuralisPlayer.exe> <暫存資料夾>
全新資料夾（升頻、等化器關閉，音量 100%，輸入不在音樂庫裡所以沒有 ReplayGain）：
1. 16 位元 WAV 輸入 → 結束碼 0、輸出 WAV 的樣本和輸入逐位元相同、stdout 是一行 JSON。
2. --start 0.25 --seconds 0.5 → 正好 0.5 秒、是輸入對應的那一段。
3. 已存在、沒有 --overwrite → 結束碼非 0、原檔不變；加 --overwrite → 結束碼 0。
4. 資料夾外面、用 .. 跳出去、經過指到外面的 junction → 結束碼非 0、外面沒有多出檔案。
5. AURALIS_RESEARCH_DIR 底下可以輸出。
6. 輸入檔從頭到尾沒有被改（雜湊相同）；失敗時資料夾裡沒有留下暫存檔。
"""
from __future__ import annotations

import hashlib
import json
import os
import random
import shutil
import subprocess
import sys
import wave
from pathlib import Path

RATE = 44100


def write_input(path: Path) -> bytes:
    frames = RATE  # 1 秒
    data = random.Random(147).randbytes(frames * 4)
    with wave.open(str(path), "wb") as out:
        out.setnchannels(2)
        out.setsampwidth(2)
        out.setframerate(RATE)
        out.writeframes(data)
    return data


def read_wav(path: Path) -> tuple[tuple[int, int, int], bytes]:
    with wave.open(str(path), "rb") as wav:
        return (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()), wav.readframes(wav.getnframes())


def render(exe: str, data_dir: Path, *args: str, env: dict | None = None) -> subprocess.CompletedProcess:
    return subprocess.run([exe, "--data-dir", str(data_dir), *args], capture_output=True, timeout=120,
                          env=env)


def text(run: subprocess.CompletedProcess) -> str:
    return (run.stdout + run.stderr).decode("utf-8", errors="replace").strip()


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def listing(folder: Path) -> list[str]:
    return sorted(str(p.relative_to(folder)) for p in folder.rglob("*")) if folder.exists() else []


def main() -> int:
    exe, base = sys.argv[1], Path(sys.argv[2])
    link = base / "app" / "link"
    if link.exists() or link.is_junction():
        os.rmdir(link)
    shutil.rmtree(base, ignore_errors=True)
    data_dir, outside, research, inputs = base / "app", base / "outside", base / "research", base / "input"
    for folder in (data_dir, outside, research, inputs):
        folder.mkdir(parents=True)
    source = inputs / "in.wav"
    pcm = write_input(source)
    source_hash = digest(source)
    problems: list[str] = []

    out = data_dir / "renders" / "out.wav"
    run = render(exe, data_dir, "--render", str(source), "--out", str(out))
    print("整首：", run.returncode, text(run))
    if run.returncode != 0 or not out.exists():
        problems.append(f"整首算圖失敗（結束碼 {run.returncode}）")
    else:
        params, frames = read_wav(out)
        if params != (2, 2, RATE) or frames != pcm:
            problems.append(f"輸出和輸入不是逐位元相同：{params}，{len(frames)} 位元組（輸入 {len(pcm)}）")
        try:
            summary = json.loads(run.stdout.decode("utf-8"))
            if summary.get("frames") != RATE or summary.get("bitPerfect") is not True:
                problems.append(f"JSON 摘要不對：{summary}")
        except json.JSONDecodeError:
            problems.append(f"stdout 不是 JSON：{run.stdout!r}")

    part = data_dir / "part.wav"
    run = render(exe, data_dir, "--render", str(source), "--out", str(part), "--start", "0.25", "--seconds", "0.5")
    print("片段：", run.returncode, text(run))
    if run.returncode != 0 or not part.exists():
        problems.append(f"--start／--seconds 算圖失敗（結束碼 {run.returncode}）")
    else:
        start = int(RATE * 0.25) * 4
        if read_wav(part)[1] != pcm[start:start + int(RATE * 0.5) * 4]:
            problems.append("--start 0.25 --seconds 0.5 的輸出不是輸入的那一段")

    if out.exists():
        before = digest(out)
        run = render(exe, data_dir, "--render", str(source), "--out", str(out), "--seconds", "0.1")
        print("已存在：", run.returncode, text(run))
        if run.returncode == 0 or digest(out) != before:
            problems.append("輸出檔已存在、沒有 --overwrite 時沒有拒絕，或原檔被改了")
        run = render(exe, data_dir, "--render", str(source), "--out", str(out), "--seconds", "0.1", "--overwrite")
        if run.returncode != 0 or len(read_wav(out)[1]) != int(RATE * 0.1) * 4:
            problems.append(f"--overwrite 沒有取代（結束碼 {run.returncode}）：{text(run)}")

    subprocess.run(["cmd", "/c", "mklink", "/J", str(link), str(outside)], check=True, capture_output=True)
    for name, target in (("外面", outside / "a.wav"), (".. 跳出", data_dir / ".." / "outside" / "b.wav"),
                         ("junction", link / "c.wav"), ("junction 下一層", link / "sub" / "d.wav")):
        run = render(exe, data_dir, "--render", str(source), "--out", str(target))
        print(f"{name}：", run.returncode, text(run))
        if run.returncode == 0:
            problems.append(f"{name}的輸出位置沒有拒絕：{target}")
    if listing(outside):
        problems.append(f"允許的資料夾外面多出了東西：{listing(outside)}")

    env = dict(os.environ, AURALIS_RESEARCH_DIR=str(research))
    run = render(exe, data_dir, "--render", str(source), "--out", str(research / "r" / "out.wav"), "--seconds",
                 "0.1", env=env)
    print("研究資料夾：", run.returncode, text(run))
    if run.returncode != 0 or not (research / "r" / "out.wav").exists():
        problems.append(f"AURALIS_RESEARCH_DIR 底下不能輸出（結束碼 {run.returncode}）")

    if digest(source) != source_hash:
        problems.append("輸入檔被改了")
    # 暫存檔是同資料夾的「<檔名>.<亂碼>」
    leftovers = [name for name in listing(data_dir) + listing(research) + listing(outside)
                 if ".wav." in Path(name).name or ".dsf." in Path(name).name]
    if leftovers:
        problems.append(f"留下了暫存檔：{leftovers}")

    os.rmdir(link)
    for problem in problems:
        print("問題：", problem)
    if not problems:
        print("離線算圖檢查通過")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
