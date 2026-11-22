#!/usr/bin/env python3
"""Keeps the native app's C++ in the repository's style (.clang-format: nvpro_core2's, with braces
attached). The renderer fork under native/ keeps nvpro's own style and is never touched.

    python scripts/clang_format.py --fix      format every C++ file of the app's that git doesn't ignore
    python scripts/clang_format.py --check    list unformatted files and fail
    python scripts/clang_format.py hook       format the file a Claude Code edit touched
                                              (reads the hook's JSON on stdin; .claude/settings.json)

Everyone must run the same clang-format major version, or files flip between two layouts. It is
found as: $FV_CLANG_FORMAT, then clang-format on PATH, then the one inside any Visual Studio
install (VS 18 ships it). Or: pip install clang-format==22.1.3.
"""

import glob
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

# The clang-format major version the app is formatted with: 22, the one Visual Studio 18 ships.
# Another major lays some constructs out differently, so it is refused, not used.
REQUIRED_MAJOR = 22

# File types that are ours to format. Slang shaders are left out until the style is settled for them.
EXTENSIONS = {".cpp", ".hpp", ".h", ".cc"}

# Top-level folders holding the native app's own code. Everything else (native/, build trees,
# fetched dependencies, the Tauri app) is never touched.
SOURCE_ROOTS = ("engine", "app")

# Where Visual Studio keeps its clang-format, for installs not on PATH.
VS_GLOBS = (
    "C:/Program Files/Microsoft Visual Studio/*/*/VC/Tools/Llvm/x64/bin/clang-format.exe",
    "C:/Program Files (x86)/Microsoft Visual Studio/*/*/VC/Tools/Llvm/x64/bin/clang-format.exe",
)

REPO = Path(__file__).resolve().parent.parent

# How many files one clang-format run of --fix is given
FIX_BATCH = 100


def major_version(exe):
    try:
        out = subprocess.run([exe, "--version"], capture_output=True, text=True, timeout=10).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    m = re.search(r"clang-format version (\d+)\.", out)
    return int(m.group(1)) if m else None


def find_clang_format():
    candidates = []
    if os.environ.get("FV_CLANG_FORMAT"):
        candidates.append(os.environ["FV_CLANG_FORMAT"])
    on_path = shutil.which("clang-format")
    if on_path:
        candidates.append(on_path)
    for pattern in VS_GLOBS:
        candidates.extend(sorted(glob.glob(pattern), reverse=True))  # newest Visual Studio first
    for exe in candidates:
        if major_version(exe) == REQUIRED_MAJOR:
            return exe
    return None


def is_ours(path):
    try:
        rel = path.resolve().relative_to(REPO)
    except ValueError:
        return False
    return path.suffix in EXTENSIONS and len(rel.parts) > 1 and rel.parts[0] in SOURCE_ROOTS


def our_sources():
    # new files too, before they are added: a check that skips them passes what was just written
    out = subprocess.run(["git", "-C", str(REPO), "ls-files", "--cached", "--others", "--exclude-standard",
                          "--", *SOURCE_ROOTS],
                         capture_output=True, text=True, check=True).stdout
    # a tracked file deleted in the working tree is listed too, and has nothing to format
    listed = dict.fromkeys(out.splitlines())  # once each: an unmerged file is listed once a stage
    return [REPO / line for line in listed if Path(line).suffix in EXTENSIONS and (REPO / line).is_file()]


def run_hook(exe):
    try:
        payload = json.load(sys.stdin)
    except json.JSONDecodeError:
        return 0
    tool_input = payload.get("tool_input") or {}
    tool_response = payload.get("tool_response") or {}
    name = tool_input.get("file_path") or tool_response.get("filePath")
    if not name:
        return 0
    path = Path(name)
    if not path.is_file() or not is_ours(path):
        return 0
    if exe is None:
        print(f"clang-format {REQUIRED_MAJOR} not found; {path.name} left unformatted", file=sys.stderr)
        return 0  # never block an edit over formatting
    subprocess.run([exe, "-i", "--style=file", str(path)], cwd=REPO, check=False)
    return 0


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "--check"
    exe = find_clang_format()
    if mode == "hook":
        return run_hook(exe)
    if mode not in ("--fix", "--check"):
        print(__doc__)
        return 2
    if exe is None:
        print(f"clang-format {REQUIRED_MAJOR} not found. Install it (pip install clang-format==22.1.3) "
              "or point FV_CLANG_FORMAT at one.", file=sys.stderr)
        return 1

    files = our_sources()
    if mode == "--fix":
        # a batch at a time: every file on one command line runs past what Windows takes
        for at in range(0, len(files), FIX_BATCH):
            subprocess.run([exe, "-i", "--style=file", *map(str, files[at:at + FIX_BATCH])], cwd=REPO, check=True)
        print(f"formatted {len(files)} files")
        return 0

    unformatted = []
    for f in files:
        result = subprocess.run([exe, "--dry-run", "--Werror", "--style=file", str(f)],
                                cwd=REPO, capture_output=True, text=True)
        if result.returncode != 0:
            unformatted.append(f.relative_to(REPO).as_posix())
    for name in unformatted:
        print(f"unformatted: {name}")
    if unformatted:
        print(f"{len(unformatted)} file(s) need: python scripts/clang_format.py --fix", file=sys.stderr)
        return 1
    print(f"{len(files)} files formatted")
    return 0


if __name__ == "__main__":
    sys.exit(main())
