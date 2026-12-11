#!/usr/bin/env python3
"""Copies the FFmpeg.AutoGen Unity runtime from the pinned submodule into AutoGen/, or checks that the copy is current.

AutoGen/ is what Unity compiles (assembly FFmpeg.AutoGen). The submodule ThirdParty~/FFmpeg.AutoGen stays the source
of truth for the binding version and for the public headers the native build checks against.

Usage: sync-autogen.py [--check]
"""
import filecmp
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "ThirdParty~" / "FFmpeg.AutoGen" / "Unity"
TARGET = ROOT / "AutoGen"
ENTRIES = ("Runtime", "Runtime.meta", "LICENSE.md", "LICENSE.md.meta")


def differences(left: Path, right: Path) -> list[str]:
    """Returns the relative paths that differ between two files or directory trees."""
    if left.is_file() or right.is_file():
        same = left.is_file() and right.is_file() and filecmp.cmp(left, right, shallow=False)
        return [] if same else [left.name]
    if not left.is_dir() or not right.is_dir():
        return [left.name]
    names = {p.name for p in left.iterdir()} | {p.name for p in right.iterdir()}
    found: list[str] = []
    for name in sorted(names):
        found += [f"{left.name}/{item}" for item in differences(left / name, right / name)]
    return found


def main() -> int:
    if not SOURCE.is_dir():
        print(f"{SOURCE} is missing: run git submodule update --init ThirdParty~/FFmpeg.AutoGen", file=sys.stderr)
        return 2
    check = "--check" in sys.argv[1:]
    stale: list[str] = []
    for entry in ENTRIES:
        stale += differences(SOURCE / entry, TARGET / entry)
    if check:
        for item in stale:
            print(f"differs: {item}")
        print("AutoGen/ matches the submodule." if not stale else "AutoGen/ is out of date: run sync-autogen.py")
        return 1 if stale else 0
    for entry in ENTRIES:
        source, target = SOURCE / entry, TARGET / entry
        if target.is_dir():
            shutil.rmtree(target)
        elif target.exists():
            target.unlink()
        if source.is_dir():
            shutil.copytree(source, target)
        else:
            TARGET.mkdir(exist_ok=True)
            shutil.copy2(source, target)
    print(f"AutoGen/ updated from {SOURCE} ({len(stale)} differing entries).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
