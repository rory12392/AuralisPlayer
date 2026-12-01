#!/usr/bin/env python3
"""T-131（AC-22-2）：主程式包的打包後檢查（cmake/AuralisPrivatePluginsCheck.cmake）擋得住研究用外掛。

用法：python check_private_plugins_package.py <cmake> <AuralisPrivatePluginsCheck.cmake> <暫存資料夾>
用假的包資料夾跑檢查：
1. 只有官方外掛（AuralisUpsampler、AuralisAsio）與 Qt 自己的外掛資料夾（沒有 plugin.json）：通過。
2. plugins\\ 底下有不是官方 id 的外掛（例：研究用外掛）：失敗，訊息寫出它的 id。
3. 建置設定的私人外掛 id 出現在包裡任何一個檔案路徑：失敗。
4. 私人外掛資料夾的路徑字串出現在包裡的文字檔：失敗。
"""
from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

OFFICIAL = "AuralisAsio,AuralisUpsampler"
PRIVATE_ID = "FixturePrivateUpsampler"
PRIVATE_DIR = "D:/somewhere/outside/private_plugins"


def make_package(root: Path, files: dict[str, str]) -> None:
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    base = {
        "AuralisPlayer.exe": "MZ",
        "plugins/AuralisUpsampler/plugin.json": '{"id": "AuralisUpsampler"}',
        "plugins/AuralisUpsampler/AuralisUpsampler.dll": "MZ",
        "plugins/platforms/qwindows.dll": "MZ",
        "licenses/soxr.txt": "license",
    }
    for name, text in {**base, **files}.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")


def run_check(cmake: str, script: str, root: Path, markers: str) -> tuple[int, str]:
    run = subprocess.run([cmake, f"-DAURALIS_PACKAGE_ROOT={root}", f"-DAURALIS_OFFICIAL_IDS={OFFICIAL}",
                          f"-DAURALIS_PRIVATE_MARKERS={markers}", "-P", script],
                         capture_output=True, timeout=60)
    return run.returncode, (run.stdout + run.stderr).decode("utf-8", errors="replace")


def main() -> int:
    cmake, script, tmp = sys.argv[1], sys.argv[2], Path(sys.argv[3])
    markers = f"{PRIVATE_ID},{PRIVATE_DIR}"
    problems = []

    root = tmp / "clean"
    make_package(root, {})
    for given in ("", markers):
        code, output = run_check(cmake, script, root, given)
        print(f"只有官方外掛（私人標記 {given or '無'}）：", code)
        if code != 0:
            problems.append(f"只有官方外掛的包被擋下：{output}")

    root = tmp / "unofficial"
    make_package(root, {f"plugins/{PRIVATE_ID}/plugin.json": f'{{"id": "{PRIVATE_ID}"}}',
                        f"plugins/{PRIVATE_ID}/{PRIVATE_ID}.dll": "MZ"})
    code, output = run_check(cmake, script, root, "")
    print("包裡有非官方的外掛：", code)
    if code == 0 or PRIVATE_ID not in output:
        problems.append(f"非官方的外掛進了包卻沒有失敗或沒寫出 id：{output}")

    root = tmp / "private-id-path"
    make_package(root, {f"licenses/{PRIVATE_ID}-notes.txt": "x"})
    code, output = run_check(cmake, script, root, markers)
    print("檔案路徑有私人外掛的 id：", code)
    if code == 0 or PRIVATE_ID not in output:
        problems.append(f"路徑有私人外掛的 id 卻沒有失敗：{output}")

    root = tmp / "private-dir-text"
    make_package(root, {"THIRD-PARTY-NOTICES.txt": f"source: {PRIVATE_DIR.replace('/', chr(92))}\\x"})
    code, output = run_check(cmake, script, root, markers)
    print("文字檔有私人外掛資料夾的路徑：", code)
    if code == 0 or "THIRD-PARTY-NOTICES.txt" not in output:
        problems.append(f"文字檔有私人資料夾的路徑卻沒有失敗：{output}")

    for problem in problems:
        print(f"失敗：{problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
