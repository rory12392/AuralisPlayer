#!/usr/bin/env python3
"""T-147（AC-26-2）：離線算圖只有開發建置有，發佈建置（AURALIS_DEV_BUILD=OFF）沒有這個功能。

1. 原始碼（任何建置都跑）：src/ 底下的 CMakeLists.txt 提到離線算圖的檔案（offline_*）都在
   if(AURALIS_DEV_BUILD) 區塊裡；src/app 裡其他檔案用到離線算圖（include、型別、函式）的每一行都在
   #ifdef AURALIS_DEV_BUILD 區塊裡（#else 那一段不算）。
2. 建好的 exe（--exe，--dev-build 是建置設定的 AURALIS_DEV_BUILD）：
   - 發佈建置：--help 沒有 --render；--render 是不認得的選項（結束碼非 0）；exe 裡沒有離線算圖的字串。
   - 開發建置（對照組）：--help 有 --render、exe 裡有那個字串，證明上面的檢查抓得到。

用法：python check_offline_render_dev_only.py --root <repo> [--exe <AuralisPlayer.exe> --dev-build ON|OFF
          --tmp <資料夾>]
      python check_offline_render_dev_only.py --self-test
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import boundary_cli

CMAKE_FILE_RE = re.compile(r"offline_(render|backend|file|paths)\.(cpp|h)")
CODE_TOKEN_RE = re.compile(r'offline_(render|backend|file|paths)\.h|OfflineRender|runOfflineRender|renderTrack|'
                           r'renderOptions|kRender(Rejected|Failed)|OfflineBackend|RenderFileWriter|checkRenderOutput')
DEV_IF_RE = re.compile(r"^\s*if\s*\(\s*AURALIS_DEV_BUILD\s*\)", re.IGNORECASE)
IF_RE = re.compile(r"^\s*if\s*\(", re.IGNORECASE)
ENDIF_RE = re.compile(r"^\s*endif\s*\(", re.IGNORECASE)
ELSE_RE = re.compile(r"^\s*else(if)?\s*\(", re.IGNORECASE)
# 只用在離線算圖的字串（QStringLiteral 是 UTF-16）
MARKER = "離線算圖".encode("utf-16-le")


def scan_cmake(path: Path, rel: str) -> list[str]:
    found = []
    stack: list[bool] = []  # 每層 if 是不是開發建置、而且還沒進 else
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        code = line.split("#", 1)[0]
        if DEV_IF_RE.match(code):
            stack.append(True)
            continue
        if IF_RE.match(code):
            stack.append(False)
            continue
        if ELSE_RE.match(code) and stack:
            stack[-1] = False
            continue
        if ENDIF_RE.match(code) and stack:
            stack.pop()
            continue
        if CMAKE_FILE_RE.search(code) and not any(stack):
            found.append(f"{rel}:{number}：離線算圖的檔案不在 if(AURALIS_DEV_BUILD) 裡")
    return found


def scan_code(path: Path, rel: str) -> list[str]:
    found = []
    stack: list[bool] = []
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        directive = line.strip()
        if directive.startswith("#if"):
            stack.append(bool(re.match(r"#ifdef\s+AURALIS_DEV_BUILD\b|#if\s+defined\(AURALIS_DEV_BUILD\)",
                                       directive)))
            continue
        if directive.startswith(("#else", "#elif")) and stack:
            stack[-1] = False
            continue
        if directive.startswith("#endif") and stack:
            stack.pop()
            continue
        if CODE_TOKEN_RE.search(line.split("//", 1)[0]) and not any(stack):
            found.append(f"{rel}:{number}：用到離線算圖但不在 #ifdef AURALIS_DEV_BUILD 裡")
    return found


def scan(root: Path) -> list[str]:
    found = []
    for path in sorted((root / "src").rglob("CMakeLists.txt")):
        found += scan_cmake(path, path.relative_to(root).as_posix())
    for path in sorted((root / "src" / "app").glob("*")):
        if path.suffix in (".cpp", ".h") and not path.name.startswith("offline_"):
            found += scan_code(path, path.relative_to(root).as_posix())
    return found


def check_exe(exe: str, dev_build: bool, tmp: Path) -> list[str]:
    found = []
    env = dict(os.environ, QT_COMMAND_LINE_PARSER_NO_GUI_MESSAGE_BOXES="1")
    tmp.mkdir(parents=True, exist_ok=True)
    help_run = subprocess.run([exe, "--help"], capture_output=True, timeout=60, env=env)
    has_option = "--render" in (help_run.stdout + help_run.stderr).decode("utf-8", errors="replace")
    has_marker = MARKER in Path(exe).read_bytes()
    if dev_build:
        if not has_option or not has_marker:
            found.append(f"對照組：開發建置的 exe 應該有 --render（help：{has_option}，字串：{has_marker}），"
                         "檢查本身可能失效")
        return found
    if has_option:
        found.append("發佈建置的 --help 有 --render")
    if has_marker:
        found.append("發佈建置的 exe 裡有離線算圖的字串")
    run = subprocess.run([exe, "--data-dir", str(tmp), "--render", str(tmp / "in.wav"), "--out",
                          str(tmp / "out.wav")], capture_output=True, timeout=60, env=env)
    output = (run.stdout + run.stderr).decode("utf-8", errors="replace")
    if run.returncode == 0 or "render" not in output:
        found.append(f"發佈建置認得 --render（結束碼 {run.returncode}）：{output.strip()}")
    return found


def self_test() -> int:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        (root / "src" / "app").mkdir(parents=True)
        (root / "src" / "core").mkdir(parents=True)
        (root / "src" / "app" / "CMakeLists.txt").write_text(
            "add_executable(app main.cpp offline_paths.cpp)\n"           # 違規 1
            "if(AURALIS_DEV_BUILD)\n  target_sources(app PRIVATE offline_render.cpp)\n"
            "  if(WIN32)\n    target_sources(app PRIVATE offline_file.cpp)\n  endif()\n"
            "else()\n  target_sources(app PRIVATE offline_backend.cpp)\nendif()\n",  # 違規 2
            encoding="utf-8")
        (root / "src" / "core" / "CMakeLists.txt").write_text(
            "# offline_render.cpp 只在註解\nadd_library(core offline_backend.cpp)\n",  # 違規 3
            encoding="utf-8")
        (root / "src" / "app" / "main.cpp").write_text(
            '#include "offline_render.h"\n'                                   # 違規 4
            "#ifdef AURALIS_DEV_BUILD\n#include \"offline_render.h\"\nint a = runOfflineRender();\n"
            "#else\nint b = kRenderRejected;\n#endif\n"                       # 違規 5
            "#ifdef OTHER\nOfflineRenderOptions o;\n#endif\n"                 # 違規 6
            "// renderTrack 只在註解\n", encoding="utf-8")
        (root / "src" / "app" / "offline_render.cpp").write_text("renderTrack();\n", encoding="utf-8")
        found = scan(root)
    return boundary_cli.report_self_test(found, 6, len(found) == 6)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path)
    parser.add_argument("--exe")
    parser.add_argument("--dev-build", default="")
    parser.add_argument("--tmp", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if args.root is None:
        parser.error("需要 --root 或 --self-test")
    violations = scan(args.root)
    if args.exe:
        dev_build = args.dev_build.upper() in ("ON", "1", "TRUE", "YES")
        violations += check_exe(args.exe, dev_build, args.tmp or Path(tempfile.gettempdir()))
    if violations:
        print("離線算圖不能進發佈建置：")
        for line in violations:
            print(f"  {line}")
        return 1
    print("離線算圖只在開發建置：檢查通過")
    return 0


if __name__ == "__main__":
    sys.exit(main())
