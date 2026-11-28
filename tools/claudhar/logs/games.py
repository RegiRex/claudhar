#!/usr/bin/env python3
# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.
"""Per-interval derived figures for every game session in Claudhar logs of any version:
frames, speed, draws, draws per frame, ms per frame, microseconds per draw (all-in), and the
shader-side costs, with each session's settings.

Usage: python3 -I games.py <log>... [--csv]
"""
import re
import sys

N = r"[\d.]+"
REFRESH = 268111856.0 / 4481136.0
start = re.compile(r"\[\s*(%s)\].*Starting application .*/([^/]+)$" % N)
version = re.compile(r"Azahar Version: (\w+)")
setting = re.compile(r"(Renderer_UseResolutionFactor|Renderer_ShadersAccurateMul|"
                     r"Stereoscopy_Factor3d|Stereoscopy_Render3d|"
                     r"Stereoscopy_Render_3d_to_which_display|Renderer_DisableRightEyeRender|"
                     r"Renderer_FrameLimit|Core_CPUClockPercentage|System_IsNew3ds|"
                     r"Claudhar_PrepareBeforeStart|Renderer_Simulate3DSGPUTimings|"
                     r"Renderer_SkipDuplicateFrames|Renderer_DisableSpirvOptimizer): (\S+)")
drv = re.compile(r"VK_DRIVER: (.*)$")
cache = re.compile(r"(No pipeline cache found|Loading pipeline cache for title_id=\w+ with size (\d+) KB)")
shading = re.compile(
    r"\[\s*(%s)\].*Claudhar shading(?: at exit)?: requested (\d+), drawn (\d+) \(specialized "
    r"GPU-vertex (\d+), specialized CPU-vertex (\d+), ubershader GPU-vertex (\d+), ubershader "
    r"CPU-vertex (\d+)\), empty (\d+), invalid (\d+), CPU-vertex fallbacks (\d+), building: "
    r"specialized (\d+), GPU-vertex ubershader (\d+)" % N)
timing = re.compile(
    r"Claudhar timing: (\d+) frames in (%s) s(?:, speed (\d+)%%, slowest second (\d+)%%)?[;,] "
    r"slowest(?: frame)? (\d+) ms, (\d+) over 50 ms; CPU vertex shading of fallbacks (\d+) ms; "
    r"(?:pipeline cache lookups on|pipelines created on) the emulation thread (\d+)"
    r"(?: \(\d+ found\))? in (%s) ms" % (N, N))

sessions = []
cur = None
ver = "?"
for path in [a for a in sys.argv[1:] if not a.startswith("--")]:
    prev = None
    pend = None
    for line in open(path, encoding="utf-8", errors="replace"):
        line = line.rstrip("\n")
        if m := version.search(line):
            ver = m.group(1)
        if m := start.search(line):
            cur = dict(game=m.group(2)[:28], ver=ver, t0=float(m.group(1)), set={}, rows=[],
                       driver="?", cache="?", log=path.split("/")[-1][:8])
            sessions.append(cur)
            prev = None
            continue
        if cur is None:
            continue
        if m := setting.search(line):
            cur["set"][m.group(1)] = m.group(2)
        elif m := drv.search(line):
            cur["driver"] = "Turnip" if "urnip" in m.group(1) else "Qualcomm"
        elif m := cache.search(line):
            cur["cache"] = "cold" if m.group(1).startswith("No") else f"warm {m.group(2)}K"
        elif (m := shading.search(line)) and "at exit" not in line:
            vals = [int(x) for x in m.groups()[1:]]
            base = prev or [0] * len(vals)
            pend = (float(m.group(1)), [v - b for v, b in zip(vals, base)], vals)
            prev = vals
        elif (m := timing.search(line)) and pend:
            frames, secs = int(m.group(1)), float(m.group(2))
            t, d, vals = pend
            pend = None
            drawn = d[1]
            speed = 100.0 * frames / (REFRESH * secs) if secs else 0
            cur["rows"].append(dict(
                t=t - cur["t0"], frames=frames, speed=speed, drawn=drawn,
                dpf=drawn / frames if frames else 0, mspf=1000.0 * secs / frames if frames else 0,
                uspd=1e6 * secs / drawn if drawn else 0, slow=int(m.group(5)), s50=int(m.group(6)),
                cpuv=int(m.group(7)), lk=int(m.group(8)), lkms=float(m.group(9)),
                uber=100.0 * (d[4] + d[5]) / drawn if drawn else 0,
                cpud=d[5] + d[3], bs=vals[9], bu=vals[10]))

for s in sessions:
    st = s["set"]
    print(f"\n== {s['game']} | build {s['ver']} | {s['driver']} | "
          f"{st.get('Renderer_UseResolutionFactor', '?')}x | cache {s['cache']} | "
          f"3D depth {st.get('Stereoscopy_Factor3d', '?')} mode {st.get('Stereoscopy_Render3d', '?')} "
          f"display {st.get('Stereoscopy_Render_3d_to_which_display', '?')} | "
          f"accurate mul {st.get('Renderer_ShadersAccurateMul', '?')} | "
          f"limit {st.get('Renderer_FrameLimit', '?')} | log {s['log']}")
    if not s["rows"]:
        print("   (no ledger lines)")
        continue
    print("      t frames  spd%   drawn  drw/fr  ms/fr us/drw slow >50  cpuV   lk  lkms uber% "
          "cpuDrw  bld")
    for r in s["rows"]:
        print(f"  {r['t']:5.0f} {r['frames']:6d} {r['speed']:5.0f} {r['drawn']:7d} {r['dpf']:7.0f} "
              f"{r['mspf']:6.1f} {r['uspd']:6.1f} {r['slow']:4d} {r['s50']:3d} {r['cpuv']:5d} "
              f"{r['lk']:4d} {r['lkms']:5.0f} {r['uber']:5.1f} {r['cpud']:6d} "
              f"{r['bs']:>3}/{r['bu']:<3}")
