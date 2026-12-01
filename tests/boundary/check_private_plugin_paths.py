#!/usr/bin/env python3
"""T-131（AC-22-2、AC-22-3）：repo 裡沒有指向研究用外掛資料夾的路徑字串。

研究用外掛的原始碼在兩個 repo 之外，用 CMake 選項指過去建置；repo（含還沒 commit、沒被 .gitignore 排除的檔案）
不能寫死那個資料夾，也不能出現研究用外掛的 id。檢查：
1. 任何檔案把這個 CMake 選項設成絕對路徑（磁碟代號、UNC、/ 或 ~ 開頭）：違規。佔位字（<路徑>）、變數、
   repo 裡的測試用假外掛（tests/fixtures/private_plugins）不算。
2. 建置設定指向 repo 外的資料夾時（--private-dir，CMake 傳入）：那個資料夾的路徑字串（/ 與 \\ 兩種寫法，
   不分大小寫）與它的外掛 id（--ids）出現在任何檔案：違規。指向 repo 裡面（測試用假外掛）時不檢查這一項。

用法：python check_private_plugin_paths.py --root <repo> [--private-dir <資料夾> --ids <id,id>]
      python check_private_plugin_paths.py --self-test
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import boundary_cli

# 選項名稱分兩段寫，這支腳本自己才不會被規則 1 掃到
OPTION = "AURALIS_PRIVATE_" + "PLUGINS_DIR"
ASSIGN_RE = re.compile(OPTION + r"""(?::\w+)?["']?\s*[=:]\s*["']?([^"'\s;,)]+)""")
ABSOLUTE_RE = re.compile(r"^([A-Za-z]:[\\/]|[\\/]|~)")
FIXTURE_DIR = "tests/fixtures/private_plugins"
MAX_BYTES = 2 * 1024 * 1024


def repo_files(root: Path) -> list[Path]:
    """git 追蹤的檔案加上還沒 commit、沒被 .gitignore 排除的檔案（刪掉的不算）。"""
    out = subprocess.run(["git", "-C", str(root), "ls-files", "--cached", "--others", "--exclude-standard", "-z"],
                         check=True, capture_output=True).stdout.decode("utf-8")
    return [root / name for name in out.split("\0") if name and (root / name).is_file()]


def read_text(path: Path) -> str | None:
    if path.stat().st_size > MAX_BYTES:
        return None
    data = path.read_bytes()
    if b"\0" in data[:8192]:
        return None
    return data.decode("utf-8", errors="replace")


def scan_files(root: Path, files: list[Path], private_dir: Path | None, ids: list[str]) -> list[str]:
    needles: list[str] = []
    id_res: list[re.Pattern[str]] = []
    if private_dir is not None:
        resolved = private_dir.resolve()
        if not resolved.is_relative_to(root.resolve()):
            posix = resolved.as_posix().rstrip("/")
            needles = [posix.lower(), posix.replace("/", "\\").lower()]
            id_res = [re.compile(rf"\b{re.escape(i)}\b", re.IGNORECASE) for i in ids if i]
    violations: list[str] = []
    for path in sorted(files):
        text = read_text(path)
        if text is None:
            continue
        rel = path.relative_to(root).as_posix()
        for number, line in enumerate(text.splitlines(), 1):
            for match in ASSIGN_RE.finditer(line):
                value = match.group(1)
                if ABSOLUTE_RE.match(value) and FIXTURE_DIR not in value.replace("\\", "/"):
                    violations.append(f"{rel}:{number}: 研究用外掛的資料夾寫死成絕對路徑：{value}")
            lower = line.lower()
            for needle in needles:
                if needle in lower:
                    violations.append(f"{rel}:{number}: 出現研究用外掛資料夾的路徑")
                    break
            for id_re in id_res:
                if id_re.search(line):
                    violations.append(f"{rel}:{number}: 出現研究用外掛的 id")
    return violations


def self_test() -> int:
    with tempfile.TemporaryDirectory() as tmp_raw:
        # 暫存路徑可能是 8.3 短檔名（CI runner 的 RUNNER~1），scan_files 會 resolve 成長檔名，先展開才比得到
        tmp = Path(tmp_raw).resolve()
        root = Path(tmp) / "repo"
        root.mkdir()
        outside = Path(tmp) / "outside" / "research"
        outside.mkdir(parents=True)
        bad = {
            "a.ps1": f"cmake --preset windows-debug -D{OPTION}=E:\\Research\\plugins",
            "CMakeUserPresets.json": f'{{ "{OPTION}": "D:/lab/plugins" }}',
            "notes.md": f"建置時指向 {outside.as_posix().replace('/', chr(92))}",
            "b.txt": "SecretUpsamplerX 的量測",
        }
        good = {
            "c.md": f"用 -D{OPTION}=<路徑> 一起建置",
            "d.cmake": f'if(NOT {OPTION} STREQUAL "")',
            "e.ps1": f"-D{OPTION}={FIXTURE_DIR}",
            "f.py": f'f"-D{OPTION}={{fixture}}"',
            "g.txt": "SecretUpsamplerXL 是另一個字",
        }
        for name, text in {**bad, **good}.items():
            (root / name).write_text(text, encoding="utf-8")
        found = scan_files(root, list(root.iterdir()), outside, ["SecretUpsamplerX"])
        flagged = {line.split(":", 1)[0] for line in found}
        ok = len(found) == len(bad) and flagged == set(bad)
        return boundary_cli.report_self_test(found, len(bad), ok)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path)
    parser.add_argument("--private-dir", type=Path)
    parser.add_argument("--ids", default="")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if args.root is None:
        parser.error("需要 --root 或 --self-test")
    root = args.root.resolve()
    private_dir = args.private_dir if args.private_dir and str(args.private_dir) else None
    violations = scan_files(root, repo_files(root), private_dir, args.ids.split(","))
    if violations:
        print("repo 裡有指向研究用外掛的字串：")
        for line in violations:
            print(f"  {line}")
        return 1
    print("repo 裡沒有研究用外掛的路徑與 id")
    return 0


if __name__ == "__main__":
    sys.exit(main())
