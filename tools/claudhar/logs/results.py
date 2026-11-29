#!/usr/bin/env python3
# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.
"""Prints one row per game session in the format of docs/device_logs/results.csv, from
Claudhar logs of 0.0.7-alpha or later (the rows need the Claudhar frame lines).

Usage: python3 -I results.py <log>... [--build NAME] [--date YYYY-MM-DD] [--skip SECONDS]
                                      [--header]

The start-up is left out by one rule for every game: the first 20 seconds of timed play,
which is the first two 10-second log intervals of a session (the ledger starts timing at the
first frame, so loading before it is not part of them). A session with no interval after
that gives no row; it is named on standard error.

--skip SECONDS changes the 20 (0, 10, 30, ...; whole intervals are left out until that much
timed play has passed). A row made with it is a person's choice, not the rule: say so where
the row is kept. --header prints the column names first.

Checked against the ten 0.0.9-alpha rows of results.csv, which were made by hand from the two
logs in docs/device_logs/raw: the rule gives five of them figure for figure (Sonic with
Accurate Multiplication on, the four of Xenoblade). Luigi's Mansion cold differs in one
figure, 129.8 frames over 50 ms per minute for 129.9, because this script divides by the
frame time the log prints (170.1 s) and the row was made with 170 s. Sonic with Accurate
Multiplication off has eleven intervals where the row has ten: its first one holds the
race's start with 112 ms of CPU vertex shading and was taken out by hand (speed, frame
time, guest, GPU commands, worker wait, passes and draws agree; the lowest second, frames
over 50 ms and slowest frame are that interval's). The two Fire Emblem rows and Luigi's
Mansion warm were made leaving out 10 seconds; with --skip 10 all three come out figure for
figure. The scene is the one column this script never fills.

Columns, as in results.csv:
  build         --build if given, else the commit in the log's "Azahar Version:" line. The
                log does not hold the alpha's name, so give it: --build 0.0.10-alpha.
  game          the game's file name without its extension and bracketed parts.
  driver, res   Turnip or Qualcomm from the VK_DRIVER line; the resolution factor.
  cache         cold = "No pipeline cache found"; warm = a cache file was loaded;
                regenerated = one was loaded but the shader cache said it "needs
                regeneration", so the session built its pipelines again.
  scene         left empty: a person writes what was played.
  accurate_mul, depth_pct   Renderer_ShadersAccurateMul and Stereoscopy_Factor3d as logged.
  intervals     the number of log intervals the row covers.
  speed_med, speed_min, speed_max   median, lowest and highest interval speed in %.
  slowest_sec_min   the lowest "slowest second" of any covered interval.
  ms_frame_med, guest_ms, gpu_cmd_ms, worker_wait_ms, passes_per_frame   medians of the frame
                line's ms per frame, guest CPU and services, GPU commands, wait for the Vulkan
                worker and render passes.
  draws_per_frame   median of an interval's draws divided by its frames.
  over50_per_min    frames over 50 ms per minute of frame time in the covered intervals.
  slowest_frame_max_ms   the longest single frame in them.
  over50_startup    frames over 50 ms in the intervals left out before the first covered one.
  log_date      --date if given, else the first yyyy-mm-dd in the log's file name (a device
                log's name holds its start date from 0.0.10-alpha on).
A median of an even number of intervals is the mean of the middle two, rounded half to even
at the column's precision.
"""
import csv
import re
import statistics
import sys

N = r"[\d.]+"
start = re.compile(r"Starting application .*/([^/]+)$")
version = re.compile(r"Azahar Version: (\w+)")
setting = re.compile(r"(Renderer_UseResolutionFactor|Renderer_ShadersAccurateMul|"
                     r"Stereoscopy_Factor3d): (\S+)")
driver = re.compile(r"VK_DRIVER: (.*)$")
cache = re.compile(r"(No pipeline cache found|Loading pipeline cache for title_id|"
                   r"cache needs regeneration)")
shading = re.compile(r"Claudhar shading: requested \d+, drawn (\d+) ")
timing = re.compile(
    rf"Claudhar timing: (?P<frames>\d+) frames in (?P<secs>{N}) s, speed (?P<spd>\d+)%, "
    rf"slowest second (?P<sec>\d+)%; slowest frame (?P<slow>\d+) ms, (?P<s50>\d+) over 50 ms")
frame = re.compile(
    rf"Claudhar frame: (?P<ms>{N}) ms per frame: guest CPU and services (?P<guest>{N}), GPU "
    rf"commands (?P<gpu>{N}) .* the Vulkan worker (?P<ww>{N}) ms, .*; per frame (?P<rp>{N}) "
    rf"render passes")
HEADER = ("build,game,driver,res,cache,scene,accurate_mul,depth_pct,intervals,speed_med,"
          "speed_min,speed_max,slowest_sec_min,ms_frame_med,guest_ms,gpu_cmd_ms,worker_wait_ms,"
          "passes_per_frame,draws_per_frame,over50_per_min,slowest_frame_max_ms,over50_startup,"
          "log_date").split(",")


def option(name, default):
    """The value after `name` on the command line, or `default`."""
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else default


def game_name(file_name):
    """A game's file name without its extension, bracketed parts and joining signs."""
    name = re.sub(r"\([^)]*\)", "", file_name.rsplit(".", 1)[0])
    return " ".join(name.replace(" - ", " ").replace(" & ", " ").split())


def read_sessions(path, build):
    """The game sessions of one log, each with its settings and its timed intervals."""
    sessions = []
    cur = None
    drawn = logged = 0
    for line in open(path, encoding="utf-8", errors="replace"):
        line = line.rstrip("\n")
        if m := version.search(line):
            build = option("--build", m.group(1))
        if m := start.search(line):
            cur = dict(game=game_name(m.group(1)), build=build, set={}, driver="?", cache="?",
                       rows=[])
            sessions.append(cur)
            drawn = logged = 0
        elif cur is None:
            continue
        elif m := setting.search(line):
            cur["set"][m.group(1)] = m.group(2)
        elif m := driver.search(line):
            cur["driver"] = "Turnip" if "urnip" in m.group(1) else "Qualcomm"
        elif m := cache.search(line):
            cur["cache"] = {"No": "cold", "Lo": "warm", "ca": "regenerated"}[m.group(1)[:2]]
        elif m := shading.search(line):
            drawn = int(m.group(1))
        elif m := timing.search(line):
            # The draws since the last line that had timings: a shading line can also be
            # written alone, when a rule counter changes.
            row = {k: float(v) for k, v in m.groupdict().items()}
            row["draws"] = drawn - logged
            logged = drawn
            cur["rows"].append(row)
        elif (m := frame.search(line)) and cur["rows"] and "ms" not in cur["rows"][-1]:
            cur["rows"][-1].update({k: float(v) for k, v in m.groupdict().items()})
    return sessions


def result_row(session, skip, date):
    """The results.csv row of one session, or None when no interval is left to cover."""
    rows = [r for r in session["rows"] if "ms" in r]
    played = 0.0
    covered, startup50 = [], 0
    for r in rows:
        # Tenths are what the log prints; an interval of "10.0 s" counts as ten seconds.
        wanted = round(played, 1) >= skip and r["frames"] > 0
        played += r["secs"]
        if wanted:
            covered.append(r)
        elif not covered:
            startup50 += int(r["s50"])
    if not covered:
        return None

    def med(key, digits):
        return f"{statistics.median(r[key] for r in covered):.{digits}f}"

    speeds = [r["spd"] for r in covered]
    minutes = sum(r["secs"] for r in covered) / 60.0
    for r in covered:
        r["dpf"] = r["draws"] / r["frames"]
    values = session["set"]
    return [
        session["build"], session["game"], session["driver"],
        values.get("Renderer_UseResolutionFactor", "?") + "x", session["cache"], "",
        values.get("Renderer_ShadersAccurateMul", "?"), values.get("Stereoscopy_Factor3d", "?"),
        len(covered), med("spd", 0), f"{min(speeds):.0f}", f"{max(speeds):.0f}",
        f"{min(r['sec'] for r in covered):.0f}", med("ms", 1), med("guest", 1), med("gpu", 1),
        med("ww", 2), med("rp", 1), med("dpf", 0),
        f"{sum(r['s50'] for r in covered) / minutes:.1f}",
        f"{max(r['slow'] for r in covered):.0f}", startup50, date]


def main():
    """Reads every log named on the command line and prints its sessions' rows."""
    skip = float(option("--skip", "20"))
    valued = ("--build", "--date", "--skip")
    paths = [a for i, a in enumerate(sys.argv[1:], 1)
             if not a.startswith("--") and sys.argv[i - 1] not in valued]
    out = csv.writer(sys.stdout, lineterminator="\n")
    if "--header" in sys.argv:
        out.writerow(HEADER)
    for path in paths:
        in_name = re.search(r"\d{4}-\d{2}-\d{2}", path.split("/")[-1])
        date = option("--date", in_name.group(0) if in_name else "")
        for session in read_sessions(path, option("--build", "?")):
            row = result_row(session, skip, date)
            if row:
                out.writerow(row)
            else:
                print(f"no row: {session['game']} ({session['cache']}) has no interval after "
                      f"the start-up", file=sys.stderr)


if __name__ == "__main__":
    main()
