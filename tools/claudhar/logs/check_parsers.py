#!/usr/bin/env python3
# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.
"""Runs the log scripts over the sample log in testdata/ and compares what they print with
the outputs kept beside it, so that a change to a script or to a log line's text shows.

Usage: python3 -I check_parsers.py [--update]

The sample, testdata/0.0.10-alpha_sample.txt, holds every "Claudhar ...:" line of
0.0.10-alpha at least once (testdata/README.md says how it was made). For each command
below the script's standard output must equal testdata/<name>.expected, and nothing may be
written to standard error: ledger3.py reports there any line it does not understand.
Trailing spaces are not compared (games.py pads its last column). --update writes the
expected files from the current output instead; read the difference before committing it.
Exits 0 when everything matches, 1 otherwise.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SAMPLE = os.path.join(HERE, "testdata", "0.0.10-alpha_sample.txt")
# Name of the expected file, the script, and its arguments after the sample.
RUNS = [
    ("ledger3", "ledger3.py", []),
    ("ledger3_frame_seconds", "ledger3.py", ["--frame", "--seconds"]),
    ("games", "games.py", []),
    ("fit", "fit.py", []),
    ("results", "results.py", ["--build", "0.0.10-alpha", "--date", "2026-11-29", "--header"]),
]
# The lines the sample must hold, by the name that follows "Claudhar ".
KINDS = ["shading", "timing", "frame", "seconds", "commands", "threads", "builds",
         "stream buffers", "memory", "mark", "swapchain", "image", "build threads",
         "shading at exit"]


def main():
    """Runs every command and reports each difference; returns the exit status."""
    failed = False
    sample = open(SAMPLE, encoding="utf-8").read()
    for kind in KINDS:
        if f"Claudhar {kind}: " not in sample:
            print(f"FAIL sample: no 'Claudhar {kind}:' line")
            failed = True
    for name, script, arguments in RUNS:
        run = subprocess.run([sys.executable, "-I", os.path.join(HERE, script), SAMPLE]
                             + arguments, capture_output=True, text=True)
        output = "".join(line.rstrip() + "\n" for line in run.stdout.splitlines())
        expected_path = os.path.join(HERE, "testdata", name + ".expected")
        if "--update" in sys.argv[1:]:
            with open(expected_path, "w", encoding="utf-8") as file:
                file.write(output)
        expected = open(expected_path, encoding="utf-8").read()
        problems = []
        if run.returncode != 0:
            problems.append(f"exit status {run.returncode}")
        if run.stderr:
            problems.append("standard error: " + run.stderr.strip())
        if output != expected:
            ours, theirs = output.splitlines(), expected.splitlines()
            line = next((i for i, (a, b) in enumerate(zip(ours, theirs)) if a != b),
                        min(len(ours), len(theirs)))
            problems.append(f"output differs from {name}.expected at line {line + 1}")
        print(f"{'FAIL' if problems else 'ok  '} {script} {' '.join(arguments)}".rstrip())
        for problem in problems:
            print(f"     {problem}")
        failed = failed or bool(problems)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
