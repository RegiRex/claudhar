# Proposal for 0.0.10-alpha (2026-11-28)

From the first 0.0.9 logs (`docs/PHASE1_UBERSHADER.md`, "0.0.9-alpha on the Thor") and
the six reviewed investigations in `docs/analysis/2026-11-28_0.0.9_investigations.md`,
which hold the file and line for each item. The owner has agreed to it; parts A to C are
built as 0.0.10-alpha.

## Status (0.0.10-alpha as built; nothing has run on a device)

What was built is described in `docs/PHASE1_UBERSHADER.md`, "Measurements, log files and
three fixes (0.0.10-alpha)" and "Counters". A third defect found while building item 5
(a submit begun inside another on Qualcomm's driver) is fixed as well, with the owner's
agreement.

1. Done. The native side names and prunes the files; the newest 8 are judged by when they
   were last written; two starts in one second share a file.
2. Done. The build and device lines are written when the log file is created.
3. Done, as a `Claudhar mark:` line one frame after the toggle. Only while a game runs.
4. Done. The blit helper's three passes, which never had a barrier, now get one too.
5. Done, by the second way: the uploads come first and the pass is begun again if a submit
   ended it.
6. Done, changed from the draft: sixteen figures per second, with the guest's share, the
   worker's busy time, unfinished submissions and vertex KiB; without game frames,
   ubershader draws and submit time per second.
7. Done. The frame's "new images" are all images created, not the frame line's "new
   surfaces"; frames over 50 ms were counted already.
8. Done, in a line of its own (`Claudhar commands:`), not in the frame line.
9. Done: the bytes copied and the vertices they span. The vertices a draw uses are not
   counted.
10. Done, with the worker's wait for the submit lock added. The unfinished count is not
    refreshed per frame on devices that use timeline semaphores (the Thor does not).
11. Done, changed: per pool and interval the builds finished, their builder time, the wait
    for shader modules, the longest build and the longest wait in the queue, not a line
    per build. One more clock read for a pipeline build that had to wait for a shader
    module.
12. Done.
13. Done. There are seven stream buffers, not six.

Scripts: `ledger3.py` reads the new lines and has `--seconds`. `results.py` prints the rows
for `results.csv`, with the scene left to fill in; it does not write the file.
`check_parsers.py` runs the scripts over a sample log in the new formats.

14 to 18. Not started: held for 0.0.11 as planned, each waiting for its figure from a
device log of this build.

Found while tracing item 5 and left for the owner: a second submit begun inside a submit on
drivers that are given a submit at the end of a pass (Qualcomm's, ARM's).

Of the tests at the end of this page, the hold-the-pose test and the Dark Moon cold opening
are in the 0.0.10-alpha notes, to be run on that build.

0.0.9 moved the limit. Xenoblade and Sonic are now held by the emulation thread, Dark
Moon by the GPU, and what the owner feels (stalls in cold starts, long frames, slow
seconds, a slowdown at the sky and the ground) happens inside the 10-second averages the
log keeps. The investigations found candidates for each and could prove none, because
the log does not record them. So 0.0.10 is a build that fixes the logs, fixes two defects
and measures; the speed changes follow in 0.0.11, chosen by what it shows. Each item
lands as its own commit.

## A. Logs (the owner has agreed)

1. One log file per process, named with the application ID and start time and never
   renamed; keep the newest 8. Share Log sends this process's file after a game, or the
   previous one before a game. The crash report reads only this application's files.
2. The build line in every log, including the first process after setup.
3. Turbo: a toggle also prints the ledger counters, so a marked moment can be read.

## B. Defects found by reading (no log shows either)

4. At a target switch, record the end-of-pass barrier for the images of the pass that
   ends, not the new framebuffer's.
5. Begin a draw's pass after its vertex and index uploads (or begin it again after one
   that submitted), so a stream buffer that waits for the GPU cannot leave a draw outside
   a pass.

## C. Measurements, all on existing timing points, none per draw

6. **Seconds.** One `Claudhar seconds:` line per interval with every second's frames,
   draws, time split, waits and passes; rate every second, carrying the open one across
   the log line. Drafted in `docs/analysis/2026-11-28_draft_per-second_record.diff`
   (its profile part compiles; the hooks are not built).
7. **The slowest frame's make-up** (guest, GPU commands, presenting, each wait, new
   surfaces) and counts of frames over 20, 33, 50 and 100 ms.
8. **"GPU commands" in its four parts:** command lists, memory fills, display transfers
   and copies, DMA. The four timing sites exist, so this adds no clock reads.
9. **Vertex bytes copied per frame,** for the unexplained 1–2 ms in Xenoblade.
10. **The Vulkan worker:** its busy time, time in queue submits, submissions the GPU has
    not finished, the longest single wait of each kind, the present lock and acquire
    times, and the present mode at swapchain creation.
11. **Builds:** how long each pipeline build took, per pool, and the ubershader draws in
    frames over 50 ms. This is what decides item 14.
12. **"Another target" split** into a change of colour or depth presence on the same
    image, and a real change of target. This is what decides item 15.
13. Rare events timed and logged only when slow: image memory created or freed over
    2 ms, and which stream buffer stalled.

`ledger3.py` reads the new lines; a new `results.py` writes a build's rows into
`docs/device_logs/results.csv`.

## D. Held for 0.0.11, each waiting for the figure named

14. **Shorter cold-start stalls** (Dark Moon at 4x: frames of 150–590 ms): build the
    pipelines the current frame needs first, and give specialized builds more or
    higher-priority threads. Waits for item 11.
15. **One pass across draws that only add or drop depth** (Dark Moon: 17–60 target
    changes per frame). Saves between nothing and 6.8 ms in its busiest scene. Risky at
    a stale depth address. Waits for item 12.
16. **Less repeated work per draw** (Sonic, Xenoblade): skip the dirty-region update when
    nothing changes, reuse the texture descriptor sets, remember the render target and
    texture lookups, compare with the last draw before hashing. Estimated 1.5–2.5 ms of
    Sonic's 12 ms frame from reading the code; not measured. Waits for items 8 and 9.
17. **Copy only the vertices a draw uses,** if item 9 shows the copy is the cost.
18. **Relax the per-frame wait for the worker,** only if item 10 shows it has room.

Not proposed: smaller memory blocks (the cost of the 256 MiB flip is unmeasured; item 13
measures it); a switch restoring a pass per draw area (0.0.7 is that build).

## Tests the owner can run on 0.0.9 now

- **Xenoblade, hold the pose:** at one spot with turbo on, 30 s level, 30 s at the sky,
  30 s level, 30 s at the ground, turbo off and on at each change; once at 4x, once at
  2x. A penalty that shrinks at 2x is on the GPU side.
- **Dark Moon cold opening at 1x and at 2x on Turnip,** comparing after the first 30 s:
  stalls that shrink with resolution are GPU time on ubershader draws.
- **Pop-in:** was it in warm runs too, or only cold ones? Then the same route warm with
  Accurate Multiplication on, judged on the second run (the first after switching the
  setting is cold).
- Xenoblade with 3D Depth 0%: the game then draws one eye.
