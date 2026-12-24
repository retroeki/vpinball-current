#!/usr/bin/env python3
# license:GPLv3+
"""
Regression test for PatchMultiplicationInSubCall (Bug 54177), run through the REAL
patcher (corpus_harness/patch_corpus), not a copy of its pattern.

Bug (Jurassic Park LE (Stern 2019) v1.3, 2026-12-24): the rule turns the sub call
`AddScore (x)*2` into `AddScore 2*(x)`, but it also took `If` for a sub name and only
the whole part of a decimal number:

    If (ActiveBall.X-195.77417)*0.422618 + ... < 0 Then Exit Sub
        -> If 0*(ActiveBall.X-195.77417).422618 + ... < 0 Then Exit Sub

which does not compile, so the table never starts.

    python3 test_multiplication_in_sub_call.py PATCH_CORPUS_BINARY
"""
import os
import subprocess
import sys
import tempfile

# (what, line in the table, line after the patcher)
CASES = [
    ("If with a decimal factor (Jurassic Park LE)",
     "If (ActiveBall.X-195.77417)*0.422618 + (ActiveBall.Y-989.6491)*0.906308 < 0 Then Exit Sub", None),
    ("If with a whole factor", "If (a+b)*2 > 5 Then c = 1", None),
    ("If whose bracket holds the whole condition", "If (Abs(a)*2 > 5) Then c = 1", None),
    ("ElseIf, any case", "ELSEIF (a+b)*2 > 5 Then", None),
    ("While", "While (a+b)*2 > 5", None),
    ("Case", "Case (a+b)*2", None),
    ("If after a colon", "c = 1 : If (a+b)*2 > 5 Then c = 2", None),
    ("sub call, whole factor", "AddScore (a+b)*2", "AddScore 2*(a+b)"),
    ("sub call, decimal factor", "AddScore (a+b)*2.5", "AddScore 2.5*(a+b)"),
    ("sub call, factor below one, more arguments", "Foo (a-1)*0.25, b", "Foo 0.25*(a-1), b"),
    ("method call, more arguments", "vpmTimer.AddTimer (ii-1)*200, b", "vpmTimer.AddTimer 200*(ii-1), b"),
    ("a sub whose name starts with If", "IfHit (a+b)*2", "IfHit 2*(a+b)"),
]


def main():
    binary = os.path.abspath(sys.argv[1])
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        raw, out = os.path.join(tmp, "raw"), os.path.join(tmp, "out")
        os.mkdir(raw)
        for i, (_, line, _) in enumerate(CASES):
            with open(os.path.join(raw, f"case{i:02}.vbs"), "w", newline="") as f:
                f.write(f"Option Explicit\r\n' MARK\r\n\t{line}\r\n")
        subprocess.run([binary, raw, out], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for i, (what, line, want) in enumerate(CASES):
            with open(os.path.join(out, f"case{i:02}.vbs"), newline="") as f:
                got = f.read().split("' MARK")[1].splitlines()[1].strip()
            want = want or line
            print(f"{'PASS' if got == want else 'FAIL'}  {what}")
            if got != want:
                failures += 1
                print(f"        want {want}\n        got  {got}")
    print(f"\n{'ALL PASS' if not failures else 'FAILURES'} ({failures} failure(s))")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
