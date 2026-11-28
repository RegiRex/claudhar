#!/usr/bin/env python3
# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.
"""Least-squares fit of frame time against draws per frame for steady intervals (no shader
work, not at the turbo cap), per game, driver and resolution. Usage: fit.py <log>..."""
import re, sys, runpy, io, contextlib
sys.argv = [sys.argv[0]] + sys.argv[1:]
buf = io.StringIO()
with contextlib.redirect_stdout(buf):
    ns = runpy.run_path(__file__.replace("fit.py", "games.py"))
import os
MIN_DRAWS = float(os.environ.get("MIN_DRAWS", "0"))
groups = {}
for s in ns["sessions"]:
    key = (s["game"][:22], s["driver"], s["set"].get("Renderer_UseResolutionFactor", "?"))
    for r in s["rows"]:
        steady = (r["cpuv"] <= 20 and r["lkms"] <= 30 and r["uber"] <= 0.5 and r["s50"] <= 2
                  and r["speed"] < 340 and r["frames"] > 100 and r["dpf"] >= MIN_DRAWS)
        if steady:
            groups.setdefault(key, []).append((r["dpf"], r["mspf"]))
for key, pts in sorted(groups.items()):
    n = len(pts)
    if n < 4:
        print(key, f"n={n} (too few)")
        continue
    mx = sum(p[0] for p in pts) / n
    my = sum(p[1] for p in pts) / n
    sxx = sum((p[0] - mx) ** 2 for p in pts)
    sxy = sum((p[0] - mx) * (p[1] - my) for p in pts)
    slope = sxy / sxx if sxx else 0
    icpt = my - slope * mx
    syy = sum((p[1] - my) ** 2 for p in pts)
    r2 = (sxy * sxy / (sxx * syy)) if sxx and syy else 0
    lo = min(p[0] for p in pts); hi = max(p[0] for p in pts)
    print(f"{key[0]:<24} {key[1]:<9} {key[2]}x  n={n:3d}  draws/frame {lo:5.0f}-{hi:5.0f}  "
          f"ms/frame = {icpt:5.2f} + {slope*1000:5.2f} us x draws   r2={r2:.2f}  "
          f"mean {my:5.1f} ms at {mx:5.0f} draws")
