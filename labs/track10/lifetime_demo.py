#!/usr/bin/env python3
"""Track 10 lab: watch Python read a dead C++ object, then watch the fixes.

Needs the `lifetime_lab` module (built with the Python bindings) on PYTHONPATH:

    PYTHONPATH=build/linux-gcc/python python labs/track10/lifetime_demo.py
    set PYTHONPATH=build\\local\\python\\Release && python labs\\track10\\lifetime_demo.py

Each scenario runs in a fresh interpreter, because the buggy ones are
undefined behaviour: they may print garbage, print the right answer by luck
(the freed memory still holds the old bytes), or crash the process. Under
AddressSanitizer they stop with "heap-use-after-free" (see docs/labs/track10.md).
"""
import subprocess
import sys
import textwrap

SCENARIOS = {
    "bug 1: reference policy, game deleted": """
        g = lab.Game(); pos = g.current_unsafe(); del g; churn()
        print(repr(pos.fen()))
    """,
    "bug 1b: reference policy, vector reallocated": """
        g = lab.Game(); pos = g.current_unsafe()
        for m in ["e2e4", "e7e5", "g1f3", "b8c6", "f1b5"]: g.play(m)
        churn(); print(repr(pos.fen()))
    """,
    "bug 2: NumPy view with a capsule base, game deleted": """
        g = lab.Game(); a = g.planes_unsafe(); del g; churn()
        print("pieces:", a.sum(), "(should be 32)")
    """,
    "fix 1a: copy": """
        g = lab.Game(); pos = g.current(); del g; churn()
        print(repr(pos.fen()))
    """,
    "fix 1b: reference_internal (keep_alive)": """
        g = lab.Game(); pos = g.current_view(); del g; churn()
        print(repr(pos.fen()))
    """,
    "fix 2: the game is the array's base": """
        g = lab.Game(); a = g.planes(); del g; churn()
        print("pieces:", a.sum(), "(should be 32)")
    """,
}

PRELUDE = """
import gc, lifetime_lab as lab
def churn():
    gc.collect()
    # Allocate lots of blocks about the size of a Game (~3.1 KB), filled with
    # 0xAB bytes, so the allocator hands out the freed memory again.
    return [bytearray(b"\\xAB" * n) for n in range(2900, 3300, 8) for _ in range(20)]
"""


def main() -> int:
    for name, body in SCENARIOS.items():
        code = PRELUDE + textwrap.dedent(body)
        proc = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, timeout=60)
        out = (proc.stdout.strip() or proc.stderr.strip().splitlines()[-1:] or ["<no output>"])
        if isinstance(out, list):
            out = out[0] if out else ""
        status = "exit %d" % proc.returncode if proc.returncode else "ok"
        print("%-55s %-8s %s" % (name, status, out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
