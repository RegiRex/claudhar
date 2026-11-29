#!/usr/bin/env python3
# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.
"""Tabulates Claudhar's 10-second log lines (0.0.3-alpha and later; the frame and process
memory columns from 0.0.7-alpha), one row per interval, one table per game session.

Usage: python3 -I ledger3.py <log> [--frame] [--seconds]
Shading counters are cumulative in the log; the table shows each interval's change.
Default columns: t, speed %, slowest second %, slowest frame ms, frames >50 ms, fallback CPU
vertex ms, lookups (count/found/ms/max ms), drawn, specialized share %, uber GPU-vertex,
uber CPU-vertex, building specialized/GPU-vertex-uber, waits/skipped, GPU MiB, process MiB,
available MiB.
--frame adds a second table per session from the Claudhar frame lines: ms per frame, guest,
GPU commands, CPU vertex ms and vertices, presenting, limiter, waits (GPU ms and count,
worker, present frame), render passes (same target), uploads, downloads (KiB); and, from
0.0.8-alpha, a third table of what ended the render passes.

A log of 0.0.10-alpha or later has more, shown only where the log has it, so the tables of
an older log are what they were:
- The default table gains the frames over 20, 33 and 100 ms (each count includes the longer
  frames), and a second table follows it from the Claudhar builds lines: for specialized
  pipelines, GPU-vertex ubershader pipelines and shader modules the builds that finished
  (count, builder ms, of that ms waiting for shader modules, longest build, longest wait in
  the queue), then the frames over 50 ms (count, their ms, their draws, of them ubershader
  GPU-vertex and CPU-vertex, the ubershader's share in %) and the ubershader's share of all
  the interval's draws.
- A "Claudhar mark:" line (a turbo toggle during a game) is a row of the default table at
  its place: the log time, "turbo on" or "turbo off" when that line came just before it,
  how far into the interval it is, and the draws since the interval began. Slow image
  memory and a swapchain made during play are rows at their place too; the pools' build
  threads and the first swapchain are listed with the session's settings.
- --frame adds the slowest frame of each interval (when it ended, its length and what it was
  made of), the four parts of "GPU commands" with the vertex data copied, and the renderer's
  other threads (the Vulkan worker's busy time, of that in submits and waiting for the
  submit lock, unfinished submissions, the longest single wait of each kind, the present
  threads' longest lock hold and image acquire, and any stream buffer that stalled).
- --seconds prints one row per second from the Claudhar seconds lines: the log time the
  second ended, its length in s, speed %, frames, draws per frame, then per frame ms, guest,
  GPU commands, CPU vertex ms, presenting, limiter, the waits (GPU, worker, present frame),
  the Vulkan worker's busy ms, unfinished submissions, render passes, draw area changes and
  KiB of vertex data. A * marks a second at least 15% slower than the median second of its
  interval. The log splits the second that a log line falls into between two lines (the last
  row of one, the first of the next); the table joins the two, in the later interval, which
  is where the timing line's "slowest second" rates it. A mark is shown before the row that
  follows it or holds it.
A "Claudhar ...:" line of a kind named above whose text this script does not understand,
or understands only the beginning of, is counted and reported on standard error, so that a
changed format does not go unnoticed.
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
    rf"(?P<lkms>{N}) ms, (?P<lk2>\d+) over 2 ms, slowest (?P<lkmax>{N}) ms"
    # 0.0.10-alpha on.
    rf"(?:; frames over 20 ms (?P<o20>\d+), over 33 ms (?P<o33>\d+), over 100 ms "
    rf"(?P<o100>\d+); the slowest frame ended (?P<at>{N}) s into the interval: guest CPU and "
    rf"services (?P<fguest>{N}) ms, GPU commands (?P<fgpu>{N}), presenting (?P<fpres>{N}), "
    rf"frame limiter (?P<flim>{N}); in it waits for the GPU (?P<fwg>{N}) ms, the Vulkan worker "
    rf"(?P<fww>{N}), a free presentation frame (?P<fwp>{N}), (?P<fup>\d+) texture uploads and "
    rf"(?P<fimg>\d+) new images)?")
COUNTERS = (
    rf"requested (\d+), drawn (\d+) \(specialized GPU-vertex (\d+), "
    rf"specialized CPU-vertex (\d+), ubershader GPU-vertex (\d+), ubershader CPU-vertex (\d+)\), "
    rf"empty (\d+), invalid (\d+), CPU-vertex fallbacks (\d+), building: specialized (\d+), "
    rf"GPU-vertex ubershader (\d+), compile_waits (\d+), skipped (\d+)")
shading = re.compile("Claudhar shading: " + COUNTERS)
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
# The lines of 0.0.10-alpha. The seconds line states the order of its figures before a
# colon and then gives each second's, separated by semicolons.
seconds = re.compile(rf"\[\s*(?P<t>{N})\].*Claudhar seconds: [^:;]*:(?P<list>[-\d.; ]*)$")
commands = re.compile(
    rf"Claudhar commands: GPU commands per frame: command lists (?P<lists>{N}) ms, memory "
    rf"fills (?P<fills>{N}), display transfers and texture copies (?P<xfer>{N}), DMA "
    rf"(?P<dma>{N}); vertex data copied for GPU-vertex draws per frame: (?P<vkib>{N}) KiB, a "
    rf"span of (?P<span>{N}) vertices$")
threads = re.compile(
    rf"Claudhar threads: the Vulkan worker per frame: busy (?P<busy>{N}) ms, of that "
    rf"(?P<subm>{N}) in queue submits and (?P<lock>{N}) waiting for the submit lock; "
    rf"submissions the GPU had not finished at the end of a frame (?P<unf>{N}); longest single "
    rf"waits of the emulation thread: for the GPU (?P<mg>{N}) ms, the Vulkan worker "
    rf"(?P<mw>{N}), a free presentation frame (?P<mp>{N}); present threads: longest hold of "
    rf"the submit lock (?P<hold>{N}) ms, longest image acquire (?P<acq>{N})$")
PIPELINES = (rf"(\d+) built in ({N}) ms of builder time, of that ({N}) waiting for shader "
             rf"modules, the longest ({N}) ms, the longest wait in the queue ({N}) ms")
builds = re.compile(
    rf"Claudhar builds: specialized pipelines: {PIPELINES}; GPU-vertex ubershader pipelines: "
    rf"{PIPELINES}; shader modules: (\d+) built in ({N}) ms of builder time, the longest "
    rf"({N}) ms, the longest wait in the queue ({N}) ms; frames over 50 ms: (\d+) lasting "
    rf"({N}) ms with (\d+) draws, of them ubershader GPU-vertex (\d+) and ubershader "
    rf"CPU-vertex (\d+); the whole interval: (\d+) draws, of them ubershader GPU-vertex (\d+) "
    rf"and ubershader CPU-vertex (\d+)$")
stalls = re.compile(r"Claudhar stream buffers: waits for the GPU before a part of a stream "
                    r"buffer was used again, by buffer: (.*)$")
mark = re.compile(rf"\[\s*({N})\].*Claudhar mark: ({N}) s and (\d+) frames into the "
                  rf"interval; " + COUNTERS + "$")
turbo = re.compile(r"\[Turbo\] turbo (on|off)$")
event = re.compile(
    rf"\[\s*({N})\].*Claudhar (swapchain: \d+x\d+, \d+ images, present mode \w+ \(VSync "
    rf"setting \w+, frame limit \d+%\)|image: \w+ a \d+x\d+ image with \d+ levels and \d+ "
    rf"layers \(\d+ KiB\) took {N} ms; GPU memory: .*|build threads: [^:]+: \d+ threads at "
    rf"nice -?\d+, of \d+ hardware threads)$")
# Every per-interval or per-event line by its name, to notice one that no longer matches.
known = {"shading": shading, "timing": timing, "frame": frame, "memory": memory,
         "seconds": seconds, "commands": commands, "threads": threads, "builds": builds,
         "stream buffers": stalls, "mark": mark, "swapchain": event, "image": event,
         "build threads": event}
named = re.compile(r"Claudhar ([a-z]+(?: [a-z]+)?): ")
REFRESH = 268111856.0 / 4481136.0  # 3DS screen refreshes per second

show_frame = "--frame" in sys.argv[2:]
show_seconds = "--seconds" in sys.argv[2:]
row_fmt = ("{t:>7} {spd:>4} {sec:>4} {slow:>5} {s50:>3} {cpu:>5} {lk:>15} | {drawn:>8} "
           "{spec:>5} {ug:>6} {uc:>6} {bld:>7} {wk:>5} | {mem:>5} {proc:>5} {avail:>6}")
header = row_fmt.format(t="t", spd="spd", sec="sec", slow="slow", s50=">50", cpu="cpuV",
                        lk="lk n/f/ms/max", drawn="drawn", spec="spec%", ug="uberG",
                        uc="uberC", bld="bld s/u", wk="w/s", mem="GPU", proc="proc",
                        avail="avail")
# A mark's row: its place in the interval, then the default table's draw columns since the
# interval began.
mark_fmt = ("{t:>7} {label:<41} | {drawn:>8} {spec:>5} {ug:>6} {uc:>6} {bld:>7} {wk:>5} |")
long_fmt = " | {o20:>4} {o33:>4} {o100:>4}"
long_header = long_fmt.format(o20=">20", o33=">33", o100=">100")
frame_fmt = ("{t:>7} {ms:>5} {guest:>5} {gpu:>5} {cpuv:>5} {verts:>6} {pres:>5} {lim:>5} | "
             "{wg:>5} {wgn:>4} {ww:>5} {wp:>5} | {rp:>5} {rps:>5} {up:>5} {dn:>5} {kib:>6}")
frame_header = frame_fmt.format(t="t", ms="ms", guest="guest", gpu="gpu", cpuv="cpuV",
                                verts="verts", pres="pres", lim="lim", wg="wGPU", wgn="n",
                                ww="wWkr", wp="wPres", rp="pass", rps="same", up="upl",
                                dn="dnl", kib="KiB")
build_fmt = ("{t:>7} {sn:>4} {sms:>8} {sw:>8} {smax:>7} {sq:>7} | {un:>4} {ums:>8} {uw:>8} "
             "{umax:>7} {uq:>7} | {mn:>4} {mms:>8} {mmax:>7} {mq:>7} | {fn:>3} {fms:>6} "
             "{fd:>7} {fug:>6} {fuc:>6} {fpct:>5} | {apct:>5}")
build_header = build_fmt.format(
    t="t", sn="spec", sms="ms", sw="shWait", smax="max", sq="queue", un="uber", ums="ms",
    uw="shWait", umax="max", uq="queue", mn="mod", mms="ms", mmax="max", mq="queue", fn=">50",
    fms="ms", fd="draws", fug="uberG", fuc="uberC", fpct="uber%", apct="all%")
slowest_fmt = ("{t:>7} {at:>5} {ms:>6} {fguest:>6} {fgpu:>6} {fpres:>6} {flim:>6} | {fwg:>6} "
               "{fww:>6} {fwp:>6} | {fup:>4} {fimg:>4}")
slowest_header = slowest_fmt.format(t="t", at="at s", ms="ms", fguest="guest", fgpu="gpu",
                                    fpres="pres", flim="lim", fwg="wGPU", fww="wWkr",
                                    fwp="wPres", fup="upl", fimg="img")
command_fmt = "{t:>7} {lists:>6} {fills:>6} {xfer:>6} {dma:>6} | {vkib:>6} {span:>7}"
command_header = command_fmt.format(t="t", lists="lists", fills="fills", xfer="xfer",
                                    dma="DMA", vkib="vtxKiB", span="span")
thread_fmt = ("{t:>7} {busy:>6} {subm:>6} {lock:>6} {unf:>5} | {mg:>6} {mw:>6} {mp:>6} | "
              "{hold:>6} {acq:>6}")
thread_header = thread_fmt.format(t="t", busy="busy", subm="subm", lock="lock", unf="unfin",
                                  mg="maxGPU", mw="maxWkr", mp="maxPrs", hold="hold",
                                  acq="acq")
second_fmt = ("{t:>8} {s:>5} {spd:>4}{mark:1} {fr:>4} {dpf:>6} {ms:>7} {guest:>6} {gpu:>6} "
              "{cpuv:>5} {pres:>6} {lim:>6} | {wg:>6} {ww:>6} {wp:>6} | {wb:>6} {unf:>5} | "
              "{rp:>5} {dac:>5} {vkib:>6}")
second_header = second_fmt.format(
    t="t", s="s", spd="spd", mark="", fr="fr", dpf="drw/fr", ms="ms", guest="guest", gpu="gpu",
    cpuv="cpuV", pres="pres", lim="lim", wg="wGPU", ww="wWkr", wp="wPres", wb="wkr",
    unf="unfin", rp="pass", dac="areas", vkib="vtxKiB")

prev = None
pending = None
rows, frame_rows, end_rows = [], [], []
build_rows, slowest_rows, command_rows, thread_rows, second_rows = [], [], [], [], []
long_frames = False  # whether the session's log counts the frames over 20, 33 and 100 ms
last_turbo = None    # "on" or "off" from the newest turbo line that no mark has used
marks = []           # (frames into the interval, label) of the marks since the last log line
carried = None       # the seconds line's last, unfinished second, to join with the next line
unread = {}


def span(rec):
    """The length in seconds of one second's record: its frames times their mean length."""
    return rec["v"][0] * rec["v"][2] / 1000.0


def second_row(rec, median):
    """One row of the seconds table; a second well below `median` speed is marked."""
    for into, label in rec["marks"]:
        where = f"after {into:.0f} of the next row's {rec['v'][0]:.0f} frames" if into else \
            "before the next row"
        second_rows.append(f"{'':>8} {label}, {where}")
    (fr, draws, ms, guest, gpu, cpuv, pres, lim, wg, ww, wp, wb, unf, rp, dac, vkib) = rec["v"]
    length = span(rec)
    speed = 100.0 * fr / (REFRESH * length) if length else 0.0
    second_rows.append(second_fmt.format(
        t=f"{rec['t']:.1f}", s=f"{length:.2f}", spd=f"{speed:.0f}",
        mark="*" if speed < 0.85 * median else "", fr=f"{fr:.0f}",
        dpf=f"{draws / fr:.0f}" if fr else "-", ms=f"{ms:.2f}", guest=f"{guest:.2f}",
        gpu=f"{gpu:.2f}", cpuv=f"{cpuv:.2f}", pres=f"{pres:.2f}", lim=f"{lim:.2f}",
        wg=f"{wg:.2f}", ww=f"{ww:.2f}", wp=f"{wp:.2f}", wb=f"{wb:.2f}", unf=f"{unf:.1f}",
        rp=f"{rp:.1f}", dac=f"{dac:.0f}", vkib=f"{vkib:.0f}"))


def seconds_table(t_line, text):
    """Adds the rows of one Claudhar seconds line, written at log time `t_line`.

    The line's last record is the unfinished second the log line fell into; it is kept and
    joined with the first record of the next line, which is the rest of that second.
    """
    global carried
    recs = [dict(v=[float(x) for x in part.split()], marks=[])
            for part in text.split(";") if part.strip()]
    if any(len(r["v"]) != 16 for r in recs):
        unread["seconds"] = unread.get("seconds", 0) + 1
        return
    if not recs:
        return
    # Each record's end in log time, and the marks at their place by the frames before them.
    after = sum(span(r) for r in recs)
    frames = 0.0
    for r in recs:
        after -= span(r)
        r["t"] = t_line - after
        for at, label in marks:
            if frames <= at < frames + r["v"][0]:
                r["marks"].append((at - frames, label))
        frames += r["v"][0]
    late = [(0.0, label) for at, label in marks if at >= frames]  # at the line's last frame
    marks.clear()
    if carried:
        first = recs[0]
        # Printed times are rounded, so a record within that rounding of one second may be a
        # whole second; the two are joined only if they then make about one second.
        slack = 5e-6 * carried["v"][0]
        if span(carried) < 1.0 - slack or span(carried) + span(first) < 1.5:
            a, b = carried["v"], first["v"]
            n = a[0] + b[0]
            first["marks"] = carried["marks"] + [(at + a[0], label)
                                                 for at, label in first["marks"]]
            # Frames and draws add up; the rest are per frame, so weighted by the frames.
            first["v"] = [n, a[1] + b[1]] + [(x * a[0] + y * b[0]) / n
                                             for x, y in zip(a[2:], b[2:])]
        else:
            recs.insert(0, carried)
        carried = None
    if span(recs[-1]) < 1.0 + 5e-6 * recs[-1]["v"][0]:
        carried = recs.pop()
        carried["marks"] += late
        late = []
    speeds = sorted(100.0 * r["v"][0] / (REFRESH * span(r)) for r in recs if span(r) >= 0.5)
    median = speeds[len(speeds) // 2] if speeds else 0.0
    for r in recs:
        second_row(r, median)
    second_rows.extend(f"{'':>8} {label}, before the next row" for _, label in late)


def note(t, text):
    """A line for something that happened once: with the session's settings while the game
    loads, or as a row of the default table at its place once the intervals have begun."""
    if prev is None:
        print(f"   {text}" if text.startswith("build threads") else f"   {text} (log time {t})")
    else:
        rows.append(f"{t:>7} {text}")


def flush():
    """Prints the tables of the session that ends here and empties them for the next."""
    global long_frames, last_turbo, carried
    if rows:
        print(header + (long_header if long_frames else ""))
        print("\n".join(rows))
    if build_rows:
        print("      t  builds finished: specialized pipelines | GPU-vertex ubershader "
              "pipelines | shader modules | frames over 50 ms | all draws (0.0.10-alpha on)")
        print(build_header)
        print("\n".join(build_rows))
    if show_frame and frame_rows:
        print(frame_header)
        print("\n".join(frame_rows))
    if show_frame and end_rows:
        print("      t  passes ended per frame by (0.0.8-alpha on)")
        print("\n".join(end_rows))
    if show_frame and slowest_rows:
        print("      t  the slowest frame of each interval (0.0.10-alpha on)")
        print(slowest_header)
        print("\n".join(slowest_rows))
    if show_frame and command_rows:
        print("      t  GPU commands in ms per frame by part, vertex data copied per frame "
              "(0.0.10-alpha on)")
        print(command_header)
        print("\n".join(command_rows))
    if show_frame and thread_rows:
        print("      t  the Vulkan worker per frame | longest single waits | present threads "
              "| stream buffers that stalled (0.0.10-alpha on)")
        print(thread_header)
        print("\n".join(thread_rows))
    if show_seconds and (second_rows or carried):
        if carried:
            second_row(carried, 0.0)  # the session ended inside this second
        print("        t  each second (0.0.10-alpha on)")
        print(second_header)
        print("\n".join(second_rows))
    for table in (rows, frame_rows, end_rows, build_rows, slowest_rows, command_rows,
                  thread_rows, second_rows, marks):
        table.clear()
    long_frames = False
    last_turbo = carried = None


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
        if m.end() != len(line):  # more than this script knows follows
            unread["timing"] = unread.get("timing", 0) + 1
        if g["o20"] is not None:
            long_frames = True
            pending["long"] = long_fmt.format(**g)
            total = sum(float(g[k]) for k in ("fguest", "fgpu", "fpres", "flim"))
            g.update(t=pending["t"], ms=f"{total:.1f}")
            slowest_rows.append(slowest_fmt.format(**g))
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
        rows.append(row_fmt.format(**pending) + pending.get("long", ""))
        pending = None
        continue
    if m := seconds.search(line):
        seconds_table(float(m.group("t")), m.group("list"))
        continue
    if (m := commands.search(line)) and pending is not None and "t" in pending:
        command_rows.append(command_fmt.format(t=pending["t"], **m.groupdict()))
        continue
    if (m := threads.search(line)) and pending is not None and "t" in pending:
        thread_rows.append(thread_fmt.format(t=pending["t"], **m.groupdict()))
        continue
    if (m := stalls.search(line)) and thread_rows:
        thread_rows[-1] += f" | {m.group(1)}"
        continue
    if (m := builds.search(line)) and pending is not None and "t" in pending:
        g = m.groups()
        build_rows.append(build_fmt.format(
            t=pending["t"], sn=g[0], sms=g[1], sw=g[2], smax=g[3], sq=g[4], un=g[5], ums=g[6],
            uw=g[7], umax=g[8], uq=g[9], mn=g[10], mms=g[11], mmax=g[12], mq=g[13], fn=g[14],
            fms=g[15], fd=g[16], fug=g[17], fuc=g[18],
            fpct=f"{100 * (int(g[17]) + int(g[18])) / int(g[16]):.1f}" if int(g[16]) else "-",
            apct=f"{100 * (int(g[20]) + int(g[21])) / int(g[19]):.1f}" if int(g[19]) else "-"))
        continue
    if m := turbo.search(line):
        last_turbo = m.group(1)
        continue
    if m := mark.search(line):
        g = m.groups()
        cur = [int(x) for x in g[3:]]
        d = [c - b for c, b in zip(cur, prev or [0] * len(cur))]
        # The app asks for a mark only at a turbo toggle, right after it logs the toggle, so
        # the newest turbo line before a mark is the one that asked for it.
        label = f"mark, turbo {last_turbo}" if last_turbo else "mark"
        last_turbo = None
        marks.append((float(g[2]), f"{label} at {float(g[0]):.1f}"))
        rows.append(mark_fmt.format(
            t=f"{float(g[0]):.1f}", label=f"{label}, {g[1]} s and {g[2]} frames in",
            drawn=d[1], spec=f"{100 * (d[2] + d[3]) / d[1]:.0f}" if d[1] else "-", ug=d[4],
            uc=d[5], bld=f"{cur[9]}/{cur[10]}", wk=f"{cur[11]}/{cur[12]}"))
        continue
    if m := event.search(line):
        note(f"{float(m.group(1)):.1f}", m.group(2))
        continue
    # Reached by a line no branch above took: one of a known name that its pattern does not
    # match is counted; one that matches was only out of place (no interval open).
    if (m := named.search(line)) and m.group(1) in known:
        if not known[m.group(1)].search(line):
            unread[m.group(1)] = unread.get(m.group(1), 0) + 1
flush()
for name, count in sorted(unread.items()):
    print(f"not understood, in whole or in part: {count} 'Claudhar {name}:' line(s), of "
          f"another version than this script knows", file=sys.stderr)
