# Sample log for the log scripts

`0.0.10-alpha_sample.txt` is a made-up log in the format of 0.0.10-alpha. No device wrote
it and its figures measure nothing. It exists so that the scripts in the folder above can be
run over every log line that 0.0.10-alpha added or extended before a device log of that
build exists, and again whenever a script or a line's text changes:

```
python3 -I tools/claudhar/logs/check_parsers.py
```

runs `ledger3.py` (default, and with `--frame --seconds`), `games.py`, `fit.py` and
`results.py` over the sample and compares what they print with the `.expected` files here.
It fails when an output differs or when `ledger3.py` reports a line it does not understand.
After a deliberate change, `--update` rewrites the expected files; read their difference
before committing it.

## How the sample was made

The lines `Claudhar shading:`, `timing:`, `frame:`, `seconds:`, `commands:`, `threads:`,
`builds:`, `stream buffers:` and `mark:` were written by the code that writes them in the
app: a small host program, not kept in the repository, compiled
`src/claudhar/shading/draw_ledger.cpp` and `src/claudhar/diagnostics/frame_profile.cpp` at
commit 7418221 and drove them with made-up frames, builds, waits and two mark requests, with
a stand-in for the logging backend that prints the log file's line format. So their wording,
order and rounding are the code's own.

The other lines were written out from the format strings of files that only build with the
renderer, and compared with those strings by a script: `Claudhar memory:`
(`vk_rasterizer.cpp` and `Instance::GpuMemoryReport`), `Claudhar swapchain:`
(`vk_swapchain.cpp`), `Claudhar image:` (`vk_texture_runtime.cpp`), `Claudhar build
threads:` (`vk_pipeline_cache.cpp`) and `Claudhar shading at exit:`. The session headers
(`Starting application`, the settings, `[GameDrivers]`, `VK_DRIVER`, the pipeline cache
lines, `[Turbo]`, `Azahar Version:`) are copied in form from the 0.0.9-alpha device logs in
`docs/device_logs/raw`.

## What is in it

Two game sessions in one process's log.

- A cold start under turbo: frames of 180 ms while pipelines build, with ubershader draws
  in them; builds of all three kinds finishing in the first two intervals; a creation and a
  destruction of image memory over 2 ms; one slower second in the second interval; turbo
  switched off and on in the third, which gives two `[Turbo]` lines each followed by a
  `Claudhar mark:` line; and an interval in which two stream buffers stalled.
- A warm start at full speed on another driver, with "the same image with depth or colour
  added or dropped" among the causes that ended passes, a swapchain made again during play,
  and a slowdown that runs across a log line, so that the second the line falls into is
  rated in the later interval.

Each session ends with a `Claudhar shading at exit:` line, which the scripts leave out of
their tables.
