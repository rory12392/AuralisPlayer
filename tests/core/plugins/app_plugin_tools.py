"""外掛的主程式測試共用工具（T-204）：安裝已確認的假外掛、啟動主程式、確認選到的輸出、交路徑給它播。

播放只能走假外掛的輸出：主程式找不到記住的輸出時會退回 WASAPI 獨占、佔用真的裝置。所以主程式先不帶
路徑啟動，從日誌確認選到的輸出是假外掛的，才把音檔交給同一個行程；確認不到就結束它、測試失敗。
音檔也不用第二個 AuralisPlayer 交（第一個要是已經結束，第二個會自己變成主要的執行個體），
直接寫單一執行個體的具名管道。
"""
from __future__ import annotations

import hashlib
import json
import shutil
import subprocess
import time
import unicodedata
import wave
from pathlib import Path

# 假外掛的裝置 id（fake_plugin.cpp 的 crashplay、holdplay）
DEVICE_ID = "crash"
OUTPUT_LINE = "輸出路徑："


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def fresh_dir(data_dir: Path) -> None:
    shutil.rmtree(data_dir, ignore_errors=True)
    data_dir.mkdir(parents=True)


def install_trusted(data_dir: Path, plugin_id: str, dll: Path) -> Path:
    """放一個已確認（trust.json 有它的檔案清單）的第三方輸出外掛，回傳外掛資料夾。"""
    plugins_dir = data_dir / "plugins"
    folder = plugins_dir / plugin_id
    folder.mkdir(parents=True)
    (folder / "plugin.json").write_text(json.dumps({
        "id": plugin_id, "name": plugin_id, "type": "output", "version": "1.0.0",
        "appVersion": {"min": "0.0.1", "max": "0.0.1"}, "abi": 2, "dll": f"{plugin_id}.dll",
        "license": "MIT", "url": "https://example.invalid/"}), encoding="utf-8")
    shutil.copyfile(dll, folder / f"{plugin_id}.dll")
    files = {name: sha256(folder / name) for name in ("plugin.json", f"{plugin_id}.dll")}
    (plugins_dir / "trust.json").write_text(
        json.dumps({"version": 1, "plugins": {plugin_id: {"files": files}}}), encoding="utf-8")
    return folder


def select_output(data_dir: Path, plugin_id: str) -> None:
    """記住的輸出設成假外掛的；歌詞（會連線找歌詞）與系統媒體控制在測試裡不需要，停用。"""
    (data_dir / "settings.ini").write_text(
        f"[core]\noutputBackend={plugin_id}\noutputDevice={DEVICE_ID}\n"
        f"outputDeviceName={plugin_id}\n\n"
        "[modules]\nLYR\\enabled=false\nSMTC\\enabled=false\n", encoding="utf-8")


def make_wav(path: Path, seconds: int) -> Path:
    """無聲的 48 kHz、16 位元雙聲道 WAV。"""
    with wave.open(str(path), "wb") as out:
        out.setnchannels(2)
        out.setsampwidth(2)
        out.setframerate(48000)
        out.writeframes(bytes(48000 * 4 * seconds))
    return path


def wait_until(done, seconds: float) -> bool:
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if done():
            return True
        time.sleep(0.05)
    return bool(done())


def read_marker(path: Path) -> bytes | None:
    """讀標記；不在時是 None。主程式正在把暫存檔改名過去的那一瞬間讀不到，等一下再讀。"""
    for attempt in range(20):
        try:
            return path.read_bytes()
        except FileNotFoundError:
            return None
        except PermissionError:
            if attempt == 19:
                raise
            time.sleep(0.1)
    return None


def log_text(data_dir: Path) -> str:
    return "\n".join(path.read_text(encoding="utf-8", errors="replace")
                     for path in sorted(data_dir.rglob("*.log")))


def selected_outputs(data_dir: Path) -> list[str]:
    """日誌裡依序選過的輸出（「<輸出路徑> <裝置 id>」）。"""
    return [line.split(OUTPUT_LINE, 1)[1].strip()
            for line in log_text(data_dir).splitlines() if OUTPUT_LINE in line]


def pipe_name(data_dir: Path) -> str:
    """單一執行個體的管道名稱（src/app/single_instance.cpp；資料夾用 pathKey 的規則）。"""
    key = unicodedata.normalize("NFC", str(data_dir).replace("/", "\\")).casefold()
    return "\\\\.\\pipe\\AuralisPlayer-" + hashlib.sha1(key.encode("utf-8")).hexdigest()[:20]


def start_and_play(exe: str, data_dir: Path, plugin_id: str, wav: Path,
                   **popen) -> tuple[subprocess.Popen, str]:
    """啟動主程式，確認輸出是假外掛的之後播 wav。回傳（行程, 問題）；有問題時沒有播，行程已結束。"""
    app = subprocess.Popen([exe, "--data-dir", str(data_dir)], **popen)
    wait_until(lambda: selected_outputs(data_dir) or app.poll() is not None, 120)
    chosen = selected_outputs(data_dir)
    if app.poll() is not None or not chosen or chosen[-1] != f"{plugin_id} {DEVICE_ID}":
        code = app.poll()
        stop(app)
        return app, f"選到的輸出不是假外掛的（{chosen}，結束碼 {code}），沒有播放"
    try:
        with open(pipe_name(data_dir), "wb") as pipe:
            pipe.write(b"AURALIS-OPEN 1\n" + str(wav).encode("utf-8"))
    except OSError as error:
        stop(app)
        return app, f"音檔交不給主程式：{error}"
    return app, ""


def stop(app: subprocess.Popen) -> None:
    """直接結束自己啟動的主程式。"""
    if app.poll() is None:
        app.kill()
    app.wait(30)


def self_check(exe: str, data_dir: Path, **run) -> tuple[int, dict | None, str]:
    done = subprocess.run([exe, "--self-check", "--data-dir", str(data_dir)],
                          capture_output=True, timeout=120, **run)
    output = done.stdout.decode("utf-8", errors="replace")
    try:
        return done.returncode, json.loads(output), output
    except json.JSONDecodeError:
        return done.returncode, None, output


def plugin_entry(report: dict | None, plugin_id: str) -> dict:
    found = [p for p in (report or {}).get("plugins") or [] if p.get("id") == plugin_id]
    return found[0] if len(found) == 1 else {}


def finish(problems: list[str]) -> int:
    for problem in problems:
        print(f"失敗：{problem}")
    return 1 if problems else 0
