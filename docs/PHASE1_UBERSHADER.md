# Phase 1: zero-pause shading in Azahar's renderer

Phase 1 removes shader compile pauses and skipped draws from Azahar's Vulkan renderer
without rewriting it. This note explains the design, what is proven and how, and what is
left to measure on the Thor.

## What changed

**Before.** Azahar builds one fragment shader per 3DS fragment configuration, and one
pipeline per shader and fixed-state combination, the first time a draw needs it. With
asynchronous shaders off (the default) the draw waits for the compile: a visible pause.
With them on, draws with more than six vertices are skipped until the pipeline is ready.

**Now.** No draw waits and none is skipped:

| Draw | Pipeline built | Pipeline not built yet |
| --- | --- | --- |
| Vertices shaded on the CPU | Azahar's specialized pipeline | The **fragment ubershader**; the specialized pipeline is compiled on a worker thread meanwhile |
| Vertices shaded on the GPU (hardware shader setting) | Azahar's specialized pipeline | The draw's own vertex shader with the **fragment ubershader**. That pipeline needs one compile per vertex shader, on workers of its own; until it is built, the vertices are shaded on the CPU and drawn as in the row above |

The ubershader is one GLSL fragment shader that reads the fragment configuration from a
uniform buffer (binding 6) instead of having it compiled in. A few configuration features
change what the shader declares (the kind of texture unit 0, shadow-map rendering, custom
normal maps), so there are up to 16 variants. While the game loads, every variant is
compiled on all cores, and its pipeline is created for each render target format pair.
Those pipelines are kept in their own driver pipeline cache file
(`shaders/vulkan/pipeline/claudhar-ubershader-*.bin`), which is not tied to a game, so
later launches create them without compiling. Pipelines that differ from those only in
other fixed state (blending, write mask, logic op) are then created during play with
`VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT`: Phase 0 measured these at
0.2–0.4 ms on the Thor, from the cache, with no compile. If the driver ever refuses one,
it is compiled at once and counted as a compile wait.

GPU-vertex draws needed the extra row in 0.0.2-alpha. In 0.0.1-alpha they went to the CPU
until their specialized pipeline was built, and on the Thor that was 97% of Dark Moon's
first draws (see the device test below): Azahar's CPU vertex path, which Uberhar measured
taking most of the frame in the same opening, cannot carry them. A specialized pipeline
is needed for every fragment configuration a vertex shader is drawn with; the ubershader
pipeline only once per vertex shader, and later fixed-state variants of it come from the
driver cache. Specialized pipelines are compiled at low thread priority, so they give way
to the emulation thread when both want the same core.

Azahar's "asynchronous shader compilation" setting no longer has any effect on Vulkan; it
chose between waiting and skipping, and neither happens now.

Code: `src/claudhar/shading/fs_ubershader.*` (generator and configuration buffer),
`src/claudhar/shading/draw_ledger.*` (counters), and changes marked `Claudhar:` in
`vk_pipeline_cache.*`, `vk_graphics_pipeline.*`, `vk_rasterizer.*` and
`vk_shader_disk_cache.*`.

### Driver caches, preparing before play and quick builds (0.0.5-alpha)

- **One driver pipeline cache per GPU driver for each game.** A game's driver cache was
  named after the game and the GPU model only, and a driver that found another driver's
  file deleted it, so moving a game between drivers (0.0.4-alpha lets each game have its
  own) compiled all its pipelines again. Each driver now has its own file
  (`<title>-<GPU>-<driver>.bin`). The files of the four most recently used drivers are
  kept, in the order a `<title>-<GPU>.drivers` list records, since file times are not
  reliable through Android's storage access. A file from before 0.0.5 is renamed after
  the driver that wrote it, from its header. Two drivers that support different features
  still make the game's shader record regenerate its SPIR-V at the loading screen when the
  game moves between them; the pipelines are kept.
- **Prepare graphics before starting** (off by default, per game). Pipelines recorded in
  earlier sessions that the driver cache cannot supply are built on all cores at the
  loading screen, with a progress count, instead of in the background while the
  ubershader draws. The loading screen only waits when there is something to build: after
  a driver change, an update or a cleared driver cache. Nothing changes during play. The
  log says `Claudhar: built N pipelines before starting in T ms`.
- **Quick shader builds** (a test setting in 0.0.5 only). A specialized pipeline missing
  from the driver cache was first built with `VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT`,
  then optimized on threads of its own, the optimized pipeline replacing the quick one
  between draws. The Thor showed it does not pay on either driver (see the device test
  below): quick builds took longer than the optimized ones, ubershader draws did not fall,
  and on Qualcomm's driver the extra compiles slowed the builds that matter most. 0.0.6
  removes it.

These settings are in the Testing section of the settings, with the game's GPU driver and
the internal resolution.

### Exit, build order and lookups (0.0.6-alpha)

- **Leaving a game no longer waits for queued builds.** The pipeline cache waited for
  every queued background build when the renderer shut down, while the frontend held the
  lock the UI thread needs when the game's window goes away. With Dark Moon on Qualcomm's
  driver, dozens of builds of several seconds each were queued, and Android reported the
  app as not responding. Queued builds are now dropped (they are recorded in the disk
  cache and built at the next start), and the running ones are waited for before
  shutdown takes that lock (`PipelineCache::StopBackgroundWork`, called through
  `RasterizerInterface::StopBackgroundWork` by the Android frontend).
- **GPU-vertex ubershader pipelines first.** A GPU-vertex draw's specialized pipeline is
  queued only once its GPU-vertex ubershader pipeline is built. Both compile the draw's
  vertex shader; only the ubershader one takes the draw off the CPU, and queued together
  it waited behind the specialized builds. Those pipelines also get as many threads as the
  specialized ones (four on the Thor, two before).
- **One driver cache lookup per pipeline.** A pipeline the driver cache turned down is not
  looked up again on the emulation thread; only its background build can make it.

### Lookups, CPU vertex shading on several cores, and where frames go (0.0.7-alpha)

- **No lookup that cannot find anything.** The disk cache creates every pipeline in the
  title's record at load and tries each in the driver cache then. A pipeline first seen
  during play is not in the record, so no earlier session built it and the driver cache
  cannot hold it; it now goes straight to a background build
  (`GraphicsPipeline::SkipDriverCacheLookup`). A GPU-vertex ubershader pipeline, which is
  not recorded, skips the lookup only when no driver cache file was loaded. On Qualcomm's
  driver a lookup that found nothing took 1.7 ms on average and up to 38 ms. The timing
  line now says how many lookups found a pipeline.
- **CPU vertex shading on several cores.** A CPU-vertex draw of 64 vertices or more has
  each vertex it uses shaded once, by the emulation thread and three workers (half the
  cores less one; `PicaCore::LoadVerticesInParallel`), which claim 16 vertices at a time
  so fast and slow cores share the work. The outputs then go to the geometry pipeline in
  the draw's order on the emulation thread. A vertex shader's output depends only on its
  vertex, and Azahar's 64-entry vertex cache only saved shading a vertex again, so the
  geometry shader, primitive assembly and the rasterizer get what the loop gave them.
  Smaller draws, geometry shaders that take indices and debugged draws keep Azahar's loop.
  The parallel loop (`claudhar/jobs`) is the start of Phase 3's job system. Its first
  version had a race: a worker late from one loop could read the next loop's chunk count
  while the claim was still the old loop's and claim a chunk that did not exist, which hung
  the caller after a few hundred loops. A host stress test found it; the caller now
  changes a loop only while no worker is in one.
- **A frame-time breakdown** (`claudhar/diagnostics/frame_profile.h`), logged with the
  timings; see Counters.
- **Crash reports for Android ending a game.** The report covered native crashes, Java
  crashes and ANRs only. Android ending the app for another reason, such as low memory,
  is now reported too when the session's log shows it ended inside a game. The memory line
  adds the process's resident memory, which includes the GPU driver's shader compiler, and
  the device's available memory.

## Counters

Every 10 seconds the log has lines like

```
Claudhar shading: requested 120654, drawn 120344 (specialized GPU-vertex 101200, specialized
CPU-vertex 15022, ubershader GPU-vertex 3890, ubershader CPU-vertex 232), empty 310,
invalid 0, CPU-vertex fallbacks 120, building: specialized 4, GPU-vertex ubershader 0,
compile_waits 0, skipped 0
Claudhar timing: 897 frames in 10.0 s, speed 150%, slowest second 121%; slowest frame 21
ms, 0 over 50 ms; CPU vertex shading of fallbacks 35 ms; pipeline cache lookups on the
emulation thread 41 (38 found) in 9.6 ms, 0 over 2 ms, slowest 0.4 ms
Claudhar frame: 11.1 ms per frame: guest CPU and services 6.0, GPU commands 3.9 (CPU
vertex shading 0.4 for 310 vertices), presenting 1.1, frame limiter 0.1; waits per frame
for the GPU 0.05 ms, the Vulkan worker 0.40 ms, a free presentation frame 0.10 ms; per
frame 14.2 render passes (6.1 on the same target as the one before) and 3.1 texture
uploads; in all 12 GPU waits and 3 texture downloads (48 KiB); passes ended per frame by:
another target 6.0, a clear or load change 2.1, uploads 3.1, submits 2.0, presenting 1.0,
draw area changes inside a pass 4.0
Claudhar memory: GPU 224 MiB allocated by the renderer (no driver total); process 1630 MiB
resident, device 9504 MiB available
```

(The figures are an illustration of the format, not a measurement.)

`compile_waits` and `skipped` must be 0. Every draw the renderer is asked for is counted
as requested and again by its outcome; `skipped` is the difference, so a draw dropped by
any path shows up there. A compile wait also logs the pipeline state the driver could not
create from its cache, so the preparation can be extended to cover it. `CPU-vertex
fallbacks` counts GPU-vertex draws shaded on the CPU because no pipeline for them was
built yet; each is requested and drawn once, on the CPU. `building` counts the pipelines
queued on worker threads and not finished.

The timing line covers the same 10 seconds and shows what slows the game down without
breaking a rule. The renderer presents a frame for every 3DS screen refresh (59.83 per
second), so frames per second give the emulation speed; the slowest whole second shows a
short slowdown that the average hides. Time the emulation spent paused is left out
(0.0.3-alpha; before, a pause showed as one long frame). Then come the time the emulation
thread spent shading fallback draws' vertices, and the pipelines it created itself from the
driver cache, which should each take well under a millisecond.

The frame line (0.0.7-alpha) splits the same frames' time on the emulation thread, which
until Phase 2 runs the whole 3DS: the GPU commands the game asked for (command lists, memory
fills, display transfers, texture copies, DMA), with the CPU vertex shading inside them;
presenting the frame, without the frame limiter's sleep, which is time to spare; and the
rest, which is the guest CPU with the kernel and services. The waits are inside those
phases: for the host GPU to finish work (texture downloads, full stream buffers), for the
Vulkan worker thread to record what is queued (once per frame) and for a free presentation
frame. Render passes count because a tiled phone GPU loads and stores a pass's targets,
which costs more the higher the resolution; "on the same target" counts passes that resume
the framebuffer of the pass before, ended by a transfer or a different draw area. Waits
for the GPU and texture downloads are rare, so they are counted over the whole interval
rather than per frame; each download waits for the GPU to finish everything before it. The
memory line gives the GPU memory the process holds, from the driver
(`VK_EXT_memory_budget`), or the renderer's own allocations where the driver does not
report it, then the process's resident memory and the device's available memory.

The log file is flushed whenever its queue runs empty (0.0.2-alpha), so after a crash it
ends where the game stopped. It used to be flushed only at errors.

## Matching Azahar's shaders

The ubershader has to draw what the specialized shader draws, or a surface would change
when its specialized pipeline swaps in. It follows the generator Azahar uses for the
configuration: the SPIR-V generator by default, the GLSL generator when that setting is
off or the configuration needs it (shadow-map rendering, shadow cube textures).

Reading both generators side by side showed three places where they disagree in meaning,
not only in rounding:

| Feature | SPIR-V generator | GLSL generator and the software renderer | Ubershader |
| --- | --- | --- | --- |
| Lighting with a primary shadow | Shadow also darkens the ambient term | Shadow darkens the diffuse term only | Diffuse only; **the SPIR-V generator is fixed to match** |
| Unknown color modifier (6, 7, 10, 11, 14, 15) | 1.0 | 0.0 | Follows the generator in use |
| Unknown texture unit 0 type (6, 7) | Black | Samples unit 0 as 2D | Follows the generator in use |
| Gas fog (unimplemented) | Writes the computed depth | Writes no depth | Follows the generator in use |

The SPIR-V generator also emitted invalid SPIR-V for procedural textures with a mipmap-
linear filter (a vec4 mix with a float result type); it is fixed.

**AddSigned now subtracts 128/255, in both generators and the ubershader.** It subtracted
0.5. With 8-bit inputs that puts every result exactly halfway between two 8-bit steps, and
GLSL leaves the direction of `round()` at a tie to the implementation, so the last bit of
the sum decided it. The driver orders the additions differently in the straight-line
specialized shader and in the ubershader's branches, so the two rounded differently on a
large share of pixels, by one step times the stage's scale. Azahar's software renderer, the
reference, computes `a + b - 128` in integers; 128/255 is that value, and it never ties.
Other combiner operations cannot tie, because their results are multiples of 1/255 and 255
is odd. This changes AddSigned results by at most one step from stock Azahar. For 2D shadow textures
the SPIR-V generator reads the lighting shadow binding while the GLSL generator reads
texture unit 0; they hold the same texture when the lighting shadow selects unit 0, which
is how games use it. The ubershader reads unit 0.

Rounding: where the SPIR-V generator writes a fused multiply-add the ubershader uses
`fma()`, and where the GLSL generator writes `a * b + c` it does too. Drivers may still
fuse other multiply-add pairs differently in the two shaders (compilers decide from the
shape of the surrounding code, which the ubershader's branches change), mostly in
lighting. Depth is a single expression in both and comes out bit-identical; a color can
differ by one 8-bit step on a pixel, scaled by later combiner stages.

One case is undefined in both shaders and cannot be made to match: a procedural texture
with a mipmap filter takes its level of detail from screen-space derivatives, and Vulkan
leaves those undefined next to pixels that the scissor test has already discarded. The two
shaders can then differ along the edge of the scissor box.

## How it is checked

`claudhar-ubershader-check` (run by CI on Mesa's lavapipe) renders random fragment
configurations, built field by field so every feature and invalid value Azahar tolerates
occurs, with the specialized shader and with the ubershader, and compares color, depth and
shadow maps. Each test passes when depth matches exactly wherever both shaders drew and at
most 2% of the pixels differ by more than one step or are discarded by only one shader
(an alpha test deciding the other way on a rounded alpha). `--minimize` reduces a failing
configuration to the fewest features that still fail.

Host result (lavapipe, LLVM 20; 2026-10-28): 8,000 random configurations, 4,000 through
each generator, all pass; 7,989 are pixel-identical, and the largest color difference is 4
steps, on one test. The run under the Khronos validation layers reports no errors.

These are host results. They do not show the Thor's driver behaves the same, how fast the
ubershader is in real games, or that cold first runs no longer pause; that is the device
test below.

## Device test

Cold first run of the Luigi's Mansion: Dark Moon opening (File 1 reset, the title's shader
cache deleted) on the Thor, against stock Azahar on the same settings:

- no visible shader hitches;
- `compile_waits 0` and `skipped 0` in the log;
- the log's ubershader and fallback counts, and speed through the opening.

### 0.0.1-alpha on the Thor (2026-10-29)

Fire Emblem Awakening and Dark Moon, Vulkan, 2x, in one app session. Every ledger line had
`compile_waits 0` and `skipped 0`; the ubershader was prepared in 1,194 ms the first time
and 127–152 ms from its cache afterwards. Graphics looked right in FEA. The phase is not
passed:

- **Slowdowns.** Speed fell well below 100%, with pauses, whenever new shaders were
  needed. In Dark Moon's first 12 seconds, 31,010 of 31,963 draws were GPU-vertex draws
  shaded on the CPU, with 58 specialized pipelines still queued. Fixed in 0.0.2-alpha as
  described above; the timing line will show what remains.
- **Crash** in Dark Moon soon after the opening cutscene began. The log ends 14 s into the
  game, at its last error line, because the file was flushed only at errors; the cause is
  not known yet. 0.0.2-alpha flushes the log continuously and waits for compile jobs before
  a title switch erases a shader cache they point into (a latent use-after-free, not shown
  to be this crash).
- **Flashes** of what looked like later scenes, briefly, when the game first loaded and
  just before the crash. Not explained yet; a comparison with stock Azahar on the same
  scene would show whether Claudhar causes them.

### 0.0.2-alpha on the Thor (2026-11-03)

Sonic & All-Stars Racing Transformed at 2x and Xenoblade Chronicles 3D at 2x, then at 4x,
with turbo (a 400% speed cap). Speeds below are frames per 10 seconds against the 3DS's
59.83 per second. Every ledger line had `compile_waits 0` and `skipped 0`.

- **GPU-vertex ubershader pipelines worked.** CPU-vertex fallbacks fell to 824 of 15.7
  million draws in Sonic and 636 of 19.4 million in Xenoblade at 2x; shading them took at
  most 69 ms in any 10 seconds.
- **Speed.** Sonic held 140–160%. Xenoblade at 2x ran between 86% and 350% per 10 seconds;
  at 4x between 66% and 208%, with three 10-second stretches holding 45–66 frames over
  50 ms, that is seconds near 30% speed. Those stretches had almost no fallbacks or
  pipeline creation, so the time went elsewhere; GPU load at 4x is the likely limit but GPU
  time is not measured. The owner's view: games that ran well ran almost perfectly, with
  highs well above the best Uberhar results and lows about at Uberhar's best lows.
- **Pipeline creation** from the driver cache on the emulation thread mostly took well
  under a millisecond, but up to 14–16 ms in a game's first seconds.
- **A 14-second "frame"** in Sonic was the app paused; 0.0.3-alpha leaves pauses out.
- **Crash** in Xenoblade at 4x about 160 seconds in: the driver refused a queue submit with
  `VK_ERROR_INITIALIZATION_FAILED`, which is not a result `vkQueueSubmit` may return and
  which stock Azahar does not catch either. The cause is not known; GPU memory running out
  is one possibility. 0.0.3-alpha logs GPU memory every 10 seconds and on a failed submit,
  retries the submit once after the GPU goes idle, and puts the end of the log into the
  crash report.

### 0.0.5-alpha on the Thor (2026-11-04)

Runs from a cold cache (the game's shader cache deleted first), with turbo. Every ledger
line had `compile_waits 0` and `skipped 0`.

- **Sonic at 4x on Turnip v27, a per-game driver,** in four runs with Prepare graphics
  before starting and Quick shader builds in each combination: 120–160% once racing, with
  no difference between the runs. Turnip built a specialized pipeline in 27–28 ms on
  average; a quick (unoptimized) build took 32–35 ms, longer. Ubershader draws over a run
  were 948 without quick builds and 861 and 1,044 with them.
- **Dark Moon at 2x on Qualcomm's driver (512.676):** 9–17% for as long as it was played,
  with quick builds on and off. Each pipeline with the game's vertex shaders took seconds
  to compile (quick builds 2.7–10 s on average, optimized 0.9–5 s); about 100 were queued
  in the first 10 seconds, and the GPU-vertex ubershader pipelines finished at 2–5 per 10
  seconds. Until a draw's pipeline is built its vertices are shaded on the CPU, which took
  7–8 s of every 10 s. Driver cache lookups on the emulation thread took up to 58 ms, and up
  to 1.3 s with quick builds on.
- **Fire Emblem Awakening at 4x on Qualcomm's driver:** 102–277%, with the slowest seconds
  at 33–50% while its pipelines were built.
- **The two "crashes" leaving Dark Moon were ANRs:** shutdown waited for the queued builds
  while holding the lock the UI thread needed. The crash reports also showed the next
  launch's log instead of the crashed session's. 0.0.6 fixes both.
- **Per-game drivers and per-driver caches worked:** Sonic loaded Turnip from its unpacked
  folder, and the 0.0.4 cache file was renamed after the Qualcomm driver that wrote it.
- **Prepare graphics before starting had nothing to do**, since every run began with the
  game's shader cache deleted.

What it means: in Dark Moon on Qualcomm's driver the vertex side is the limit. The
GPU-vertex ubershader pipelines that 0.0.2 added compile too slowly there to keep draws
off the CPU (in Sonic and Xenoblade they did; there, CPU-vertex draws were a few hundred in
millions). 0.0.6 builds those pipelines first and with more threads, and puts two Azahar
settings that change the size of the shaders the driver compiles (accurate multiplication
and the SPIR-V optimizer) in the Testing section. If that is not enough, the candidates are
a vertex shader interpreter on the GPU, which needs no compile per vertex shader (RPCS3 has
one for the PS3), and shading CPU-vertex draws on several cores, planned for Phase 3.
Turnip, which compiled Sonic's pipelines in about 30 ms, may also build Dark Moon's far
faster; that is a test to run.

### 0.0.6-alpha on the Thor (2026-11-09)

With turbo (a 400% speed cap); every ledger line had `compile_waits 0` and `skipped 0`. The
owner's view: Sonic ran beautifully; Fire Emblem Awakening was excellent but still fell
sharply in battles; Xenoblade at 2x was good but not always at full speed, and at 4x ran at
50–75%; Dark Moon crashed. There was no Fire Emblem session in this log.

- **Sonic at 4x on Turnip** with Prepare graphics before starting: 119–244% from the first
  10 seconds; the only slow stretch was the first 20 seconds of racing (379 ms of CPU
  vertex shading in one interval).
- **Xenoblade at 2x on Qualcomm's driver**, three runs, the first and third after deleting
  the game's shader cache. In the cold runs, driver cache lookups on the emulation thread
  took up to 638 ms of a 10-second interval (365 lookups, 70 over 2 ms, the slowest 38 ms),
  and 184–330 ms in others. None could have found anything, since the cache had just been
  deleted; 0.0.7 skips them. The warm run, with a 2,205 KB driver cache, had at most 55 ms.
  Late in the third run, with no shader work at all (no lookups, fallbacks or builds), the
  game ran at 85–116%; earlier scenes reached 130–380%.
- **Dark Moon at 2x on Qualcomm's driver**, cold: 15% after the first interval, with CPU
  vertex shading taking 4.2–8.2 s of every 10 s. The queue of GPU-vertex ubershader
  pipelines shrank by 7–13 per 10 seconds (38, 31, 20, 7), against about 5 in 0.0.5, and
  the share of draws drawn by specialized pipelines rose from 2% to 72% in 40 seconds.
  Then the log stops, 41 seconds into the game, with no exit summary and no error, and no
  crash report followed: Android ended the process for a reason the report did not cover,
  low memory being the likeliest. 0.0.7 reports those and logs the process's memory.

What it means: the cold-start costs that remain on the emulation thread are CPU vertex
shading and, until 0.0.7, pointless lookups; 0.0.7 spreads the first over four threads and
removes the second. Xenoblade's limit at 2x, and what it loses at 4x, is not shader work;
0.0.7's frame line shows whether it is the guest CPU, the GPU commands or waits for the
GPU.

### 0.0.7-alpha on the Thor (2026-11-10)

One log, read on 2026-11-28; tables in
`docs/device_logs/2026-11-10_0.0.7_thor_fire-emblem_dark-moon.md`, crash report in
`docs/device_reports/2026-11-10_thor_crash_dark_moon_0.0.7.txt`. Both sessions used
Qualcomm's driver, a cold cache, Prepare graphics before starting, Accurate
Multiplication on and the SPIR-V optimizer off, with turbo. Every ledger line had
`compile_waits 0` and `skipped 0`.

- **Fire Emblem Awakening at 4x, Depth 1%**, 70 seconds: 106–283%. In the two fastest
  intervals a frame took 5.9–7.4 ms: guest 2.0–2.5, GPU commands 1.4–1.9, presenting
  2.2–3.2 (nearly all of it the wait for the Vulkan worker). In the last 20 seconds speed
  fell to 141% and then 106%, with 39 and 61 frames over 50 ms. Guest and GPU command time
  did not grow; the wait for the Vulkan worker went from 2–3 ms to 6.0 and 11.3 ms per
  frame. In the same intervals 8,244 and 9,908 draws used the GPU-vertex ubershader
  (200–1,549 before) while 28 and 5 specialized pipelines were building. So the drop sits
  on the Vulkan worker or the GPU, not the emulation thread, and it came with ubershader
  draws at 4x. Whether those draws are the cause is not shown; a warm run would tell.
- **Dark Moon at 2x, Depth 0%**, 41 seconds: 60%, then 24, 21 and 20%. A frame took
  70–83 ms, of which CPU vertex shading took 48–53 ms for 300,000–340,000 vertices in
  about 50 render passes; the guest took 0.2–14 ms. Shading on four threads did not make
  the cold start playable. The device's available memory fell from 7,447 to 5,753, 3,839
  and 2,353 MiB in 30 seconds, about 1.7 GB per 10 seconds, while the process's resident
  memory stayed at 1,246–1,314 MiB and the renderer's own allocations at 224 MiB. Then
  Android stopped the game, and the crash report says "low memory". That confirms the
  guess made for 0.0.6. What takes the memory is not in the process's resident figure;
  the driver's or the kernel's graphics memory is the candidate, and it is not measured.

### 0.0.7-alpha on the Thor (2026-11-28)

Six logs and two crash reports, tabulated in `docs/device_logs/2026-11-28_*.md`; crash
reports in `docs/device_reports/2026-11-28_*`. Turbo throughout unless noted. Every
ledger line had `compile_waits 0` and `skipped 0`. Two of the log files held no game.

- **Xenoblade on Qualcomm's driver, 2x and 4x, two runs each** (opening cutscene and
  battle; then the same save and route through the open world). Open world: 109–216% at
  2x, 70–95% at 4x. No shader work was involved. The game issues 200–500 render passes per
  frame, and all but 2–4 of them resume the target of the pass before. The guest takes
  4–5 ms per frame at either resolution. Going from 2x to 4x, "GPU commands" on the
  emulation thread goes from 2–4 ms to 7–9 ms and the wait for the Vulkan worker from 3–5
  to 4–7 ms; the fit over steady intervals has the same slope (8 µs per draw above 400
  draws) and a constant 7 ms more per frame at 4x. A cost that grows with resolution and
  with the pass count, not with the draw count, is what ending and resuming a pass costs
  on a tiled GPU: the target is stored and loaded each time. `RenderManager::BeginRendering`
  starts a new pass whenever the draw rectangle differs from the last pass's, which is the
  likely source; the next build should count the reasons to confirm it.
  Available device memory also fell through each session (about 6.8 GB to 2.9 GB in four
  to five minutes) with the process's resident memory flat at 1.2 GB. Sonic on Turnip
  shows no such fall. Not explained.
- **Fire Emblem Awakening at 4x on Qualcomm's driver, Depth 0%.** Cold: 161–358%, the
  low figure in an interval with 11,583 GPU-vertex ubershader draws, 59 specialized
  pipelines building and the worker wait at 4.7 ms. Warm, same battle: 375–400%, at the
  cap, worker wait 0.3–0.6 ms, including the interval where the battle sequence began
  (377%, 21 pipelines built, 3 frames over 50 ms). The battle drop is cold-cache
  ubershader work on the GPU; it does not appear warm.
- **Sonic at 4x on Turnip,** cold and warm: 123–155% in the race at about 1,700 draws per
  frame. A frame is 12–13 ms: guest 5.5–6.5, GPU commands 4.5–5.8, worker wait 1–2. Sonic
  is limited by the emulation thread, not the GPU. Memory is flat.
- **Dark Moon at 2x on Qualcomm's driver, Accurate Multiplication on,** cold: as on
  2026-11-10. 22–25% with 48–57 ms of CPU vertex shading per frame, the queue of
  GPU-vertex ubershader pipelines falling slowly (44, 34, 22, 22), and available memory
  falling 1.4–1.7 GB per 10 seconds to 2.3 GB, where the log stops.
- **The same with Accurate Multiplication off,** two sessions: the pipelines are built
  within 20 seconds (94% of draws specialized in the second interval, 100% in the third)
  and memory stops falling after the first 10 seconds. So the slow builds and the memory
  loss both belong to the vertex shaders with accurate multiplication on Qualcomm's
  compiler. Speed is still only 48–60%, because the wait for the Vulkan worker is
  16–17 ms per frame, and 37 seconds in the driver reports `ErrorDeviceLost` on a present
  submit. Both crash reports are this error; the first report's log was not received.
  The owner saw numerous graphical glitches on this driver.
- **Dark Moon at 2x on Turnip, Accurate Multiplication off,** three cold runs and one
  warm. Cold: 59% and 20–26% in the first 20 seconds (CPU vertex shading 21–35 ms per
  frame and 12–17 ms of waits for the GPU), then 76–100% with the limiter on and 107–174%
  with turbo. Warm with turbo: 131–265%. No memory loss (10.7–10.9 GB available
  throughout), no crash, no glitches seen. After the first 20 seconds of a cold run
  10–18% of draws still use the GPU-vertex ubershader, and the worker wait is 4–8 ms
  against 2 ms warm.
- **Dark Moon at 2x on Turnip, Accurate Multiplication on,** cold, three minutes: no
  crash and no memory loss, but 16–35% in most intervals and 98–131% in only three. After
  the first 40 seconds the cost is not CPU vertex shading but the wait for the Vulkan
  worker, 15–50 ms per frame, in intervals where 40,000–85,000 draws (up to 92%) use the
  GPU-vertex ubershader and 20–53 specialized pipelines are building. With the setting
  off the same scenes had 16,000–39,000 such draws and a wait of 4–8 ms. Accurate
  Multiplication makes Dark Moon much slower on both drivers; Android's default is off.

What it means. Ubershader draws cost GPU time in every game where they stay on screen
(Fire Emblem cold, Dark Moon cold on Turnip), and that shows as the worker wait. Dark Moon
on the Thor works on Turnip; on Qualcomm's driver it fails two ways, by memory with
Accurate Multiplication and by a lost device without it, which matters for the Duo.
Xenoblade's 4x cost is in render passes, not shaders or the guest.

### Render passes that span draw areas, and what ends a pass (0.0.8-alpha)

Xenoblade began 200–500 render passes per frame, nearly all on the target of the pass
before, and paid 7 ms more per frame at 4x than at 2x (the 2026-11-28 results above). Two
things in Azahar's renderer can do that on one target: a pass was keyed on the draw's
rectangle, so a draw with another viewport ended it; and several steps end the open pass
before they run (a copy of a target that a draw samples, clears, copies, uploads). The
0.0.7 log cannot say which.

- **The pass covers the whole framebuffer.** `RenderManager::BeginRendering` no longer
  takes the draw's rectangle as the render area, so moving the viewport between draws
  keeps the pass open. Each draw is still confined by the dynamic scissor, which the
  rasterizer already set to the same rectangle. Clearing passes keep their own area.
- **Every pass end is counted by its cause** (`Claudhar::Diagnostics::PassEnd`), and the
  frame line lists the causes that occurred, per frame, after the downloads: another
  target, a clear or load change, a copy of a sampled target, clears, texture copies,
  blits, mipmaps, uploads, downloads, new surfaces, submits, presenting. It ends with the
  number of draw area changes inside a pass, which are the pass ends this build removed.
  If Xenoblade's passes were ended by draw areas, its pass count falls to a handful and
  that last figure is in the hundreds; if not, the list names the step to change next.
- **Turbo.** Every game starts with turbo off: its state carried over from the last game
  while the game's speed limit did not, so it showed as on and did nothing. Each toggle
  is logged as `[Turbo] turbo on` or `off` with its time.
- **Share Log** sends the current session's log once a game has started in it. The flag
  that says so was never set, so the previous session's log was always sent.

Checked on the host only: the build and the C++ tests. Not yet run on a device.

### 0.0.9-alpha on the Thor (2026-11-28)

Two logs, tabulated in `docs/device_logs/2026-11-28_0.0.9_*.md` with the raw logs beside
them; one row per build and scene in `docs/device_logs/results.csv`. 0.0.9 is 0.0.8's
emulator code. Every ledger line had `compile_waits 0` and `skipped 0`. The findings were
each checked by a second reader; the full records are in
`docs/analysis/2026-11-28_0.0.9_investigations.md`. Turbo throughout.

**The render pass change.**

- **Xenoblade at 4x on Qualcomm's driver** issues 2–4 render passes per frame where 0.0.7
  issued 200–500, with 130–480 draw area changes inside a pass: the draw rectangle was
  what ended its passes. The opening cutscene and battle ran at a median 207–210% against
  90% (the same content in 190–200 s against 420 s); the open-world route at 191–209%
  against 84% (130 s against 280 s). A frame is 8.0–8.8 ms against 18.5–19.8. Over steady
  intervals above 400 draws the fit is 6.97 ms + 2.41 µs per draw against 14.64 + 8.47.
  One setting differs from the 0.0.7 runs: Accurate Multiplication was on then and is off
  now. It changes vertex shader code, not pass counts, and the pass count is measured.
- **Sonic (Turnip) and Fire Emblem (Qualcomm) at 4x are unchanged:** neither has draw
  area changes inside a pass. Sonic's race is 118–152%, a frame of 12–12.6 ms.
- In 0.0.7, 56 of 70 Xenoblade intervals at 4x averaged below 100%. In 0.0.9 it is 2 of
  65, both the first 10 seconds of a session with turbo off, and after a session's first
  30 seconds no second is below 101%. What the owner now sees as slowing is contrast:
  seconds at 101–135% inside intervals that average 165–242%.

**What limits each game now.**

- **Xenoblade and Sonic are limited by the emulation thread.** Xenoblade: guest 4.3 ms and
  GPU commands 2–4.4 ms of an 8 ms frame, worker wait 0.3–0.5 ms in the open world.
  Sonic: guest 5.5–6, GPU commands about 5, worker wait 1.5–2 of 12 ms. In Sonic the GPU
  command time is per draw (0.7–1.0 ms + 2.1–2.3 µs per draw). In Xenoblade it is not:
  the same route walked twice differs by 1–2 ms per frame at equal draws, and no counter
  explains it. Candidates are the copy of each draw's whole index-spanned vertex range
  (not counted) and GPU or driver load reaching the emulation thread inside that phase:
  in 0.0.7 the same figure rose from 1.9 ms at 2x to 7.9 ms at 4x in like scenes.
- **Dark Moon at 4x on Turnip is limited by the GPU.** Warm it runs 68–150% with 6–18 ms
  of an 11–25 ms frame spent waiting for the Vulkan worker; guest and GPU commands are
  3–5 and 2–3 ms. The wait is 3.5–4.6 times the wait at 2x in the same scenes. It issues
  17–60 passes per frame ended by "another target", but the wait does not follow the pass
  count (9.7 ms at 4.5 passes, 5.9 ms at 37.6). Merging those passes would save between
  nothing and 6.8 ms in the busiest scene; the log cannot narrow that. Its slowest warm
  scene (68%) is the same speed cold with no shader work, so Dark Moon is not full speed
  at 4x there on this device.
- **Dark Moon's cold start at 4x has runs of frames of 150–590 ms** (slowest second 4–24%
  in most intervals) while the 10-second speed is 55–106%. It is not the emulation
  thread: of the 45 s the cold run lost against the warm run, 38 s is the worker wait.
  The stalls occur only in intervals with ubershader draws (the two cold intervals with
  almost none have slowest frames of 63 and 74 ms, like the warm run), and the excess
  wait per ubershader draw is 394 µs at 4x against 91 µs at 2x in 0.0.7. That is GPU time
  for ubershader draws, which a draw uses exactly while its specialized pipeline is
  pending. How long each build takes is not logged; during play four threads at low
  priority build them.

**Long frames with no shader work.** Xenoblade's steady intervals have a slowest frame of
32–50 ms in 20 of 28 (mean frame 8 ms), Sonic's 24–32 ms (mean 12 ms). Claudhar's periodic
logging is not the cause (under 0.5 ms, measured from the log's own timestamps), nor the
frame limiter, lookups or downloads. A log "frame" is one 3DS refresh, so a game below
60 fps puts a game frame's work into one refresh in two or three; the 32–50 ms group is
what is unexplained. A stall while presenting was the first suspect and is weakened:
VSync is off, so a wait for the display is not expected, and 0.0.7's Fire Emblem ran 20 s
on the same path with no frame over 11 ms. The log has one maximum and averages per
interval, so the phase that holds the extra time cannot be named. Separately, whole
seconds run 30–45% below their interval's average in Xenoblade, which is sustained load
and not one long frame.

**Other findings.**

- The owner's "slows when the camera looks at the sky or the ground" in Xenoblade cannot
  be placed in 10-second averages. A hold-the-pose test on 0.0.9 (30 s per pose, turbo
  toggled at each change, at 4x and at 2x) separates GPU-side from emulation-thread cost.
- **Pop-in for a frame in Xenoblade: undetermined.** No path was found by which the pass
  change leaves stale viewport, scissor or other dynamic state. Candidates: draws shaded
  on the CPU first and on the GPU afterwards differ when Accurate Multiplication is off
  (cold sessions had about 1,700 such draws); a state's first frames on the ubershader;
  the game's own streaming. Whether it was seen in warm sessions would split them.
- **Changing Accurate Multiplication makes the next run cold.** The Fire Emblem session
  that loaded 0.0.7's 16,228 KB cache logged a settings mismatch and regenerated it.
- **Two defects found by reading, neither seen in a log.** At a target switch the barrier
  recorded for the pass that ends names the new framebuffer's images, not the old one's
  (`vk_render_manager.cpp`, inherited). And a draw's pass is begun before its vertex or
  index upload, which can wait for the GPU and submit, ending the pass, so the draw would
  be recorded outside a pass without counting as skipped; a pass ended by a submit prints
  as "submits" in the frame line, and no line in either log has it.
- **Logs were lost** when 0.0.7 and 0.0.9 shared a data folder: each start of either
  renamed the other's log and deleted the one before. A Dark Moon session that wrote a
  Turnip pipeline cache is in no log.
- Each first interval after a cache deletion has `Run out of pools` bursts (253 lines in
  the first log), and the GPU figure in Xenoblade flips between 224 and 480 MiB as a
  256 MiB block is freed and allocated again. Their cost is not measured.
