#!/usr/bin/env python3
"""Build a standalone KelpsChat Desktop executable for the current OS."""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "apps" / "python" / "kelpschat_desktop.py"
ICON = ROOT / "apps" / "macos" / "KelpsChatMac" / "Resources" / "Assets" / "KelpsChatIcon.png"


def main() -> int:
    try:
        subprocess.check_call(
            [sys.executable, "-m", "PyInstaller", "--version"],
            stdout=subprocess.DEVNULL,
        )
    except subprocess.CalledProcessError:
        print("PyInstaller nao encontrado. Instale com:")
        print("  python -m pip install -r apps/python/requirements.txt")
        return 1

    add_data_sep = ";" if os.name == "nt" else ":"
    cmd = [
        sys.executable,
        "-m",
        "PyInstaller",
        "--noconfirm",
        "--clean",
        "--onefile",
        "--windowed",
        "--name",
        "KelpsChat-Desktop",
        "--add-data",
        f"{ICON}{add_data_sep}apps/macos/KelpsChatMac/Resources/Assets",
        str(APP),
    ]

    print("Executando:", " ".join(cmd))
    return subprocess.call(cmd, cwd=ROOT)


if __name__ == "__main__":
    raise SystemExit(main())
