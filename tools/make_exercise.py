#!/usr/bin/env python3
"""Turn the finished ChessCpp sources into a Udacity-style starter project.

The repository *is* the reference solution. Code that a learner writes is
wrapped in solution markers:

    // BEGIN SOLUTION(track4): Wait for room, push, wake one consumer.
    ... the reference code ...
    // STUB return false;
    // END SOLUTION

For the chosen tracks, every marked block is replaced by

    // TODO(track4): Wait for room, push, wake one consumer.
    return false;

(the STUB lines, uncommented, keep the starter compiling). Blocks of other
tracks keep their solution, so you can do the tracks in any order.

Usage:
    python tools/make_exercise.py --list
    python tools/make_exercise.py --track 4 --out ../ChessCpp-track4
    python tools/make_exercise.py --track 4 --track 5 --out ../ChessCpp-t45
"""
from __future__ import annotations

import argparse
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE_SUFFIXES = {".hpp", ".cpp", ".h", ".cu", ".py", ".cmake", ".txt"}
SKIP_DIRS = {".git", "build", "out", ".vs", ".vscode", "__pycache__"}
NOT_EXERCISES = {"tools"}  # never rewrite the tool itself (its docstring shows the markers)

BEGIN = re.compile(r"^(?P<indent>\s*)(?://|#) BEGIN SOLUTION\((?P<track>track\d+[a-z]?)\):?\s*(?P<task>.*)$")
STUB = re.compile(r"^\s*(?://|#) STUB ?(?P<code>.*)$")
END = re.compile(r"^\s*(?://|#) END SOLUTION\s*$")


def source_files():
    for path in sorted(ROOT.rglob("*")):
        parts = set(path.relative_to(ROOT).parts)
        if path.is_file() and path.suffix in SOURCE_SUFFIXES and not ((SKIP_DIRS | NOT_EXERCISES) & parts):
            yield path


def transform(text: str, tracks: set[str], path: Path):
    """Return (new_text, number_of_blocks_stripped)."""
    out, block, count = [], None, 0
    comment = "#" if path.suffix in {".py", ".cmake", ".txt"} else "//"
    for lineno, line in enumerate(text.splitlines(keepends=True), 1):
        if block is None:
            m = BEGIN.match(line)
            if m:
                block = {"indent": m["indent"], "track": m["track"], "task": m["task"], "stubs": [], "start": lineno}
            else:
                out.append(line)
            continue
        if BEGIN.match(line):
            sys.exit(f"{path}:{lineno}: nested BEGIN SOLUTION")
        if END.match(line):
            if block["track"] in tracks:
                out.append(f"{block['indent']}{comment} TODO({block['track']}): {block['task']}\n")
                out.extend(f"{block['indent']}{s}\n" for s in block["stubs"])
                count += 1
            else:
                out.extend(block["body"] if "body" in block else [])
            block = None
            continue
        s = STUB.match(line)
        if s:
            block["stubs"].append(s["code"])
        else:
            block.setdefault("body", []).append(line)
    if block is not None:
        sys.exit(f"{path}:{block['start']}: BEGIN SOLUTION without END SOLUTION")
    return "".join(out), count


def list_tasks():
    tasks = {}
    for path in source_files():
        for lineno, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            m = BEGIN.match(line)
            if m:
                tasks.setdefault(m["track"], []).append(f"{path.relative_to(ROOT)}:{lineno}  {m['task']}")
    for track in sorted(tasks, key=lambda t: (int(re.sub(r"\D", "", t)), t)):
        print(f"{track}: {len(tasks[track])} task(s)")
        for t in tasks[track]:
            print(f"    {t}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--track", action="append", type=int, help="track number to turn into exercises (repeatable)")
    ap.add_argument("--out", type=Path, help="output directory (must not exist)")
    ap.add_argument("--list", action="store_true", help="list all exercise blocks")
    args = ap.parse_args()

    if args.list:
        return list_tasks()
    if not args.track or not args.out:
        ap.error("--track and --out are required (or use --list)")
    out = args.out.resolve()
    if out.exists():
        ap.error(f"{out} already exists")

    tracks = {f"track{n}" for n in args.track}
    shutil.copytree(ROOT, out, ignore=shutil.ignore_patterns(*SKIP_DIRS))
    total = 0
    for path in source_files():
        new_text, n = transform(path.read_text(encoding="utf-8"), tracks, path)
        total += n
        (out / path.relative_to(ROOT)).write_text(new_text, encoding="utf-8")
    print(f"Wrote {out} with {total} exercise(s) for {', '.join(sorted(tracks))}.")
    print("Read course/README.md, then build and run the tests: they fail until the TODOs are done.")


if __name__ == "__main__":
    main()
