#!/usr/bin/env python3
# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.
"""Tabulates Claudhar's 10-second log lines (0.0.3-alpha and later; the frame and process
memory columns from 0.0.7-alpha), one row per interval, one table per game session.

Usage: python3 -I ledger3.py <log> [--frame]
Shading counters are cumulative in the log; the table shows each interval's change.
Default columns: t, speed %, slowest second %, slowest frame ms, frames >50 ms, fallback CPU
vertex ms, lookups (count/found/ms/max ms), drawn, specialized share %, uber GPU-vertex,
uber CPU-vertex, building specialized/GPU-vertex-uber, waits/skipped, GPU MiB, process MiB,
available MiB.
--frame adds a second table per session from the Claudhar frame lines: ms per frame, guest,
GPU commands, CPU vertex ms and vertices, presenting, limiter, waits (GPU ms and count,
worker, present frame), render passes (same target), uploads, downloads (KiB); and, from
0.0.8-alpha, a third table of what ended the render passes.
"""
import re
import sys

N = r"[\d.]+"
start = re.compile(r"Starting application .*/([^/]+)$")
settings = re.compile(r"(Claudhar_PrepareBeforeStart|Renderer_UseResolutionFactor|"
                      r"Renderer_ShadersAccurateMul|Renderer_DisableSpirvOptimizer): (\S+)")
driver = re.compile(r"\[GameDrivers\] (\S+): driver (.*)$")
timing = re.compile(
    rf"\[\s*(?P<t>{N})\].*Claudhar timing: (?P<frames>\d+) frames in (?P<secs>{N}) s, "
    rf"speed (?P<spd>\d+)%, slowest second (?P<sec>\d+)%; slowest frame (?P<slow>\d+) ms, "
    rf"(?P<s50>\d+) over 50 ms; CPU vertex shading of fallbacks (?P<cpu>\d+) ms; pipeline "
    rf"cache lookups on the emulation thread (?P<lk>\d+)(?: \((?P<found>\d+) found\))? in "
    rf"(?P<lkms>{N}) ms, (?P<lk2>\d+) over 2 ms, slowest (?P<lkmax>{N}) ms")
shading = re.compile(
    rf"Claudhar shading: requested (\d+), drawn (\d+) \(specialized GPU-vertex (\d+), "
    rf"specialized CPU-vertex (\d+), ubershader GPU-vertex (\d+), ubershader CPU-vertex (\d+)\), "
    rf"empty (\d+), invalid (\d+), CPU-vertex fallbacks (\d+), building: specialized (\d+), "
    rf"GPU-vertex ubershader (\d+), compile_waits (\d+), skipped (\d+)")
frame = re.compile(
    rf"Claudhar frame: (?P<ms>{N}) ms per frame: guest CPU and services (?P<guest>{N}), GPU "
    rf"commands (?P<gpu>{N}) \(CPU vertex shading (?P<cpuv>{N}) for (?P<verts>{N}) vertices\), "
    rf"presenting (?P<pres>{N}), frame limiter (?P<lim>{N}); waits per frame for the GPU "
    rf"(?P<wg>{N}) ms, the Vulkan worker (?P<ww>{N}) ms, a free presentation frame "
    rf"(?P<wp>{N}) ms; per frame (?P<rp>{N}) render passes \((?P<rps>{N}) on the same target "
    rf"as the one before\) and (?P<up>{N}) texture uploads; in all (?P<wgn>\d+) GPU waits and "
    rf"(?P<dn>\d+) texture downloads \((?P<kib>\d+) KiB\)"
    rf"(?:; passes ended per frame by:(?P<ends>.*))?")
memory = re.compile(r"Claudhar memory: GPU (\d+) MiB(?:.*process (\d+) MiB resident)?"
                    r"(?:.*device (\d+) MiB available)?")

show_frame = "--frame" in sys.argv[2:]
row_fmt = ("{t:>7} {spd:>4} {sec:>4} {slow:>5} {s50:>3} {cpu:>5} {lk:>15} | {drawn:>8} "
           "{spec:>5} {ug:>6} {uc:>6} {bld:>7} {wk:>5} | {mem:>5} {proc:>5} {avail:>6}")
header = row_fmt.format(t="t", spd="spd", sec="sec", slow="slow", s50=">50", cpu="cpuV",
                        lk="lk n/f/ms/max", drawn="drawn", spec="spec%", ug="uberG",
                        uc="uberC", bld="bld s/u", wk="w/s", mem="GPU", proc="proc",
                        avail="avail")
frame_fmt = ("{t:>7} {ms:>5} {guest:>5} {gpu:>5} {cpuv:>5} {verts:>6} {pres:>5} {lim:>5} | "
             "{wg:>5} {wgn:>4} {ww:>5} {wp:>5} | {rp:>5} {rps:>5} {up:>5} {dn:>5} {kib:>6}")
frame_header = frame_fmt.format(t="t", ms="ms", guest="guest", gpu="gpu", cpuv="cpuV",
                                verts="verts", pres="pres", lim="lim", wg="wGPU", wgn="n",
                                ww="wWkr", wp="wPres", rp="pass", rps="same", up="upl",
                                dn="dnl", kib="KiB")

prev = None
pending = None
rows, frame_rows, end_rows = [], [], []


def flush():
    if rows:
        print(header)
        print("\n".join(rows))
    if show_frame and frame_rows:
        print(frame_header)
        print("\n".join(frame_rows))
    if show_frame and end_rows:
        print("      t  passes ended per frame by (0.0.8-alpha on)")
        print("\n".join(end_rows))
    rows.clear()
    frame_rows.clear()
    end_rows.clear()


for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    line = line.rstrip("\n")
    if m := start.search(line):
        flush()
        print(f"\n== {m.group(1)}")
        prev = None
        continue
    if m := driver.search(line):
        print(f"   driver: {m.group(2)}")
        continue
    if m := settings.search(line):
        print(f"   {m.group(1)} = {m.group(2)}")
        continue
    if m := shading.search(line):
        cur = [int(x) for x in m.groups()]
        base = prev or [0] * len(cur)
        d = [c - b for c, b in zip(cur, base)]
        prev = cur
        drawn = d[1]
        pending = dict(drawn=drawn,
                       spec=f"{100 * (d[2] + d[3]) / drawn:.0f}" if drawn else "-",
                       ug=d[4], uc=d[5], bld=f"{cur[9]}/{cur[10]}", wk=f"{cur[11]}/{cur[12]}")
        continue
    if (m := timing.search(line)) and pending is not None:
        g = m.groupdict()
        pending.update(t=g["t"].split(".")[0], spd=g["spd"], sec=g["sec"], slow=g["slow"],
                       s50=g["s50"], cpu=g["cpu"],
                       lk=f"{g['lk']}/{g['found'] or '?'}/{float(g['lkms']):.0f}/"
                          f"{float(g['lkmax']):.0f}")
        continue
    if (m := frame.search(line)) and pending is not None and "t" in pending:
        g = m.groupdict()
        ends = g.pop("ends")
        frame_rows.append(frame_fmt.format(t=pending["t"], **g))
        if ends:
            end_rows.append(f"{pending['t']:>7} {ends.strip()}")
        continue
    if (m := memory.search(line)) and pending is not None and "t" in pending:
        pending.update(mem=m.group(1), proc=m.group(2) or "", avail=m.group(3) or "")
        rows.append(row_fmt.format(**pending))
        pending = None
flush()
