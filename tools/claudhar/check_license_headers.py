#!/usr/bin/env python3
# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.
"""Checks Claudhar's copyleft notices on the C++ and Kotlin files Claudhar changed or added
on top of Azahar RF. The RF commit last merged is named in rf_base.txt next to this script;
every merge of RF updates it, so the files that differ from that commit are Claudhar's
changes. A new file must start with the Claudhar GPLv3-or-later header, or, when it was
taken from an Azahar fork, with that fork's GPLv3-or-later header and the Claudhar change
notice. A modified RF file keeps its own header and must carry the Claudhar change notice
near the top, as GPLv3 section 5(a) asks of modified files. Run from the repository root;
exits 1 and lists the offending files."""
import pathlib
import re
import subprocess
import sys

BASE_FILE = pathlib.Path(__file__).with_name("rf_base.txt")
HEADER = re.compile(r"\A// Copyright \d{4}(-\d{4})? Claudhar Project\n"
                    r"// Licensed under GPLv3 or any later version\n"
                    r"// Refer to the LICENSE.txt file included.\n")
# A file taken from an Azahar fork keeps the copyright line it came with.
PORTED = re.compile(r"\A// Copyright \d{4}(-\d{4})? [^\n]*Azahar Emulator Project\n"
                    r"// Licensed under GPLv3 or any later version\n"
                    r"// Refer to the LICENSE.txt file included.\n")
NOTICE = "Modified by the Claudhar Project"
EXTENSIONS = (".cpp", ".h", ".kt", ".kts")


def git(*args):
    """Runs git and returns its output lines."""
    result = subprocess.run(["git", *args], check=True, capture_output=True, text=True)
    return result.stdout.splitlines()


base = BASE_FILE.read_text(encoding="utf-8").strip()
# The base must be in this branch's history: a merge of RF that did not update rf_base.txt,
# or a typo, would otherwise compare against the wrong tree.
if subprocess.run(["git", "merge-base", "--is-ancestor", base, "HEAD"]).returncode != 0:
    print(f"{BASE_FILE}: {base} is not a commit this branch contains")
    sys.exit(1)
rf = set(git("ls-tree", "-r", "--name-only", base))
changed = [name for name in git("diff", "--name-only", "--diff-filter=AM", base, "HEAD")
           if name.endswith(EXTENSIONS)]
problems = []
for name in changed:
    with open(name, encoding="utf-8") as file:
        text = file.read()
    noticed = NOTICE in "".join(text.splitlines(keepends=True)[:6])
    if name in rf:
        if not noticed:
            problems.append(f"{name}: modified RF file without the Claudhar change notice")
    elif not HEADER.match(text) and not (PORTED.match(text) and noticed):
        problems.append(f"{name}: new file without the Claudhar GPL header")
print("\n".join(problems) or f"license notices OK ({len(changed)} changed files)")
sys.exit(1 if problems else 0)
