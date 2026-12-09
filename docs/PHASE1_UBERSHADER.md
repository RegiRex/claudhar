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

Every 10 seconds of play the log has lines like these (0.0.10-alpha; the lines are from the
made-up sample log in `tools/claudhar/logs/testdata`, written by the code that writes them
in the app, and measure nothing):

```
Claudhar shading: requested 444840, drawn 444840 (specialized GPU-vertex 420768, specialized
CPU-vertex 0, ubershader GPU-vertex 21240, ubershader CPU-vertex 2832), empty 0, invalid 0,
CPU-vertex fallbacks 2832, building: specialized 2, GPU-vertex ubershader 0, compile_waits
0, skipped 0
Claudhar timing: 1011 frames in 10.0 s, speed 169%, slowest second 123%; slowest frame 180
ms, 9 over 50 ms; CPU vertex shading of fallbacks 453 ms; pipeline cache lookups on the
emulation thread 1 (1 found) in 2.4 ms, 1 over 2 ms, slowest 2.4 ms; frames over 20 ms 11,
over 33 ms 11, over 100 ms 9; the slowest frame ended 0.2 s into the interval: guest CPU and
services 29.6 ms, GPU commands 30.4, presenting 120.0, frame limiter 0.0; in it waits for
the GPU 2.5 ms, the Vulkan worker 118.0, a free presentation frame 0.0, 0 texture uploads
and 2 new images
Claudhar frame: 9.9 ms per frame: guest CPU and services 4.2, GPU commands 3.1 (CPU vertex
shading 0.4 for 112 vertices), presenting 2.5, frame limiter 0.0; waits per frame for the
GPU 0.02 ms, the Vulkan worker 2.22 ms, a free presentation frame 0.01 ms; per frame 3.0
render passes (1.0 on the same target as the one before) and 0.0 texture uploads; in all 9
GPU waits and 0 texture downloads (0 KiB); passes ended per frame by: another target 1.0,
clears 1.0, blits 0.5, uploads 0.0, new surfaces 0.0, presenting 1.0, draw area changes
inside a pass 0.3
Claudhar seconds: frames, draws, then per frame ms, guest, GPU commands, CPU vertex shading,
presenting, limiter, GPU wait, worker wait, presentation wait, worker busy, unfinished
submissions, passes, draw area changes, vertex KiB: 74 32560 13.62 4.69 3.74 1.42 5.19 0.00
0.07 4.84 0.01 6.13 1.2 3.0 0 380; 74 32560 13.62 4.69 3.74 1.42 5.19 0.00 0.07 4.84 0.01
6.13 1.3 3.0 0 380; ...
Claudhar commands: GPU commands per frame: command lists 2.72 ms, memory fills 0.30, display
transfers and texture copies 0.10, DMA 0.00; vertex data copied for GPU-vertex draws per
frame: 380 KiB, a span of 8360 vertices
Claudhar threads: the Vulkan worker per frame: busy 4.45 ms, of that 1.19 in queue submits
and 0.02 waiting for the submit lock; submissions the GPU had not finished at the end of a
frame 1.2; longest single waits of the emulation thread: for the GPU 2.5 ms, the Vulkan
worker 118.0, a free presentation frame 0.0; present threads: longest hold of the submit
lock 2.7 ms, longest image acquire 0.6
Claudhar builds: specialized pipelines: 4 built in 2548.0 ms of builder time, of that 900.0
waiting for shader modules, the longest 862.0 ms, the longest wait in the queue 1200.0 ms;
GPU-vertex ubershader pipelines: 1 built in 1900.0 ms of builder time, of that 1200.0
waiting for shader modules, the longest 1900.0 ms, the longest wait in the queue 4.1 ms;
shader modules: 8 built in 3240.0 ms of builder time, the longest 720.0 ms, the longest wait
in the queue 105.0 ms; frames over 50 ms: 9 lasting 1620 ms with 3960 draws, of them
ubershader GPU-vertex 2700 and ubershader CPU-vertex 360; the whole interval: 444840 draws,
of them ubershader GPU-vertex 21240 and ubershader CPU-vertex 2832
Claudhar stream buffers: waits for the GPU before a part of a stream buffer was used again,
by buffer: vertices and indices 3, texture uploads 2
Claudhar memory: GPU 480 MiB in use of a 10063 MiB budget; images 12 created, 410 retired,
398 reused, 8 freed, 6 held (52 MiB); process 1094 MiB resident, device 9887 MiB available
```

The lines come in that order. The stream buffers line is written only in an interval in
which a buffer stalled. Four more lines are written when something happens, not every 10
seconds:

```
Claudhar mark: 3.3 s and 409 frames into the interval; requested 1139800, drawn 1139800
(specialized GPU-vertex 1115728, ... compile_waits 0, skipped 0
Claudhar build threads: specialized pipelines: 4 threads at nice 10, of 8 hardware threads
Claudhar swapchain: 1920x1080, 4 images, present mode Immediate (VSync setting off, frame
limit 100%)
Claudhar image: creating a 1600x960 image with 1 levels and 1 layers (6144 KiB) took 3.4 ms;
GPU memory: 736 MiB in use of a 10063 MiB budget
```

The shading, timing, frame and memory lines keep the text they had in 0.0.9-alpha; what is
new in the timing line follows its old end, and the frame line has one more cause in its
list. The scripts in `tools/claudhar/logs` read all of them (`ledger3.py`, with `--frame`
and `--seconds`; `results.py` for a row of `docs/device_logs/results.csv`).

**Shading.** `compile_waits` and `skipped` must be 0. Every draw the renderer is asked for
is counted as requested and again by its outcome; `skipped` is the difference, so a draw
dropped by any path shows up there. A compile wait also logs the pipeline state the driver
could not create from its cache, so the preparation can be extended to cover it.
`CPU-vertex fallbacks` counts GPU-vertex draws shaded on the CPU because no pipeline for
them was built yet; each is requested and drawn once, on the CPU. `building` counts the
pipelines queued on worker threads and not finished. The counters are cumulative; the
emulation thread counts them.

**Timing.** The timing line covers the same 10 seconds and shows what slows the game down
without breaking a rule. The renderer presents a frame for every 3DS screen refresh (59.83
per second), so frames per second give the emulation speed; the slowest whole second shows
a short slowdown that the average hides. Time the emulation spent paused is left out
(0.0.3-alpha; before, a pause showed as one long frame). Then come the time the emulation
thread spent shading fallback draws' vertices, and the pipelines it created itself from the
driver cache, which should each take well under a millisecond. All of it is measured on the
emulation thread, by the draw ledger at the end of each frame.

From 0.0.10-alpha the line goes on:

- **Frames over 20, 33 and 100 ms.** Each count includes the longer frames, as "over 50 ms"
  always did, so the frames between 20 and 33 ms are the first less the second. A frame at
  full speed is 16.7 ms; a frame over 33 ms took more than two refreshes. Until now only
  frames over 50 ms were counted, and Xenoblade's 32-50 ms frames in an 8 ms average were
  one maximum per interval.
- **The slowest frame's make-up:** when it ended, counted in frame time from the interval's
  start, and its own guest, GPU commands, presenting and limiter times, which add up to its
  length; the three waits inside those; and the textures uploaded and Vulkan images created
  in it. Read it to see which phase held a long frame: a wait for the worker or the GPU,
  the game's own work, or a frame in which images were made. "New images" counts every
  image created with its memory; the frame line's "new surfaces" counts only creations
  that ended an open pass, so the two need not agree. The first frame of a session and a
  frame that spans a pause are never the slowest. The renderer counts a frame from inside
  the presenting phase, so the part of presenting after that point, with the limiter's
  sleep, belongs to the next frame.
- **The slowest second** now rates every second. Seconds are counted in frame time and run
  on across a log line, so the second a line falls into is rated in the interval it ends
  in. Before, the frames after an interval's last whole second were rated nowhere.

**Frame.** The frame line (0.0.7-alpha) splits the same frames' time on the emulation
thread, which until Phase 2 runs the whole 3DS: the GPU commands the game asked for (command
lists, memory fills, display transfers, texture copies, DMA), with the CPU vertex shading
inside them; presenting the frame, without the frame limiter's sleep, which is time to
spare; and the rest, which is the guest CPU with the kernel and services. The waits are
inside those phases: for the host GPU to finish work (texture downloads, full stream
buffers), for the Vulkan worker thread to record what is queued (once per frame) and for a
free presentation frame. Render passes count because a tiled phone GPU loads and stores a
pass's targets, which costs more the higher the resolution; "on the same target" counts
passes that resume the framebuffer of the pass before, ended by a transfer or a different
draw area. Waits for the GPU and texture downloads are rare, so they are counted over the
whole interval rather than per frame; each download waits for the GPU to finish everything
before it.

The causes that ended passes (0.0.8-alpha) are, in the line's order: another target, the
same image with depth or colour added or dropped, a clear or load change, a copy of a
sampled target, clears, texture copies, blits, mipmaps, uploads, downloads, new surfaces,
submits, presenting. A cause that did not occur is left out. The second is new in
0.0.10-alpha: the next draw went to a framebuffer with the same colour image and a depth
image added or taken away, or the same depth image and the colour image added or taken
away. Until then it was counted under "another target", so "another target" in an older
log is the sum of the two in a new one. Its count per frame is how many passes a renderer
that kept one pass across such draws could save at most. It compares images, not
framebuffers, and neither pass may be a shadow pass.

**Seconds** (0.0.10-alpha). The same split for every second of the interval, so that a slow
second can be compared with its neighbours. The line states the order of its figures once
and then gives sixteen figures per second, seconds separated by semicolons: the second's
frames and draws, then per frame its length in ms, the guest's share, GPU commands, CPU
vertex shading, presenting without the limiter, the limiter, the waits for the GPU, the
worker and a presentation frame, the worker's busy time, the submissions the GPU had not
finished, render passes, draw area changes and KiB of vertex data. A second's length is its
frames times its ms per frame, and its speed 100 times its frames over 59.83 times that
length. The draw ledger ends a second when a second of frame time has passed, so a second
at 200% holds about 120 frames. The last row is usually short: the frames since the last
whole second. The first row of the next line is the rest of that second, and "slowest
second" rates the two together in the later interval; `ledger3.py --seconds` joins them. A
line has at most 12 rows; in an interval much longer than 10 seconds (a game that draws
nothing for a while) the twelfth covers the rest. A second that holds a pause has that
frame's work without its time, and a session's first second counts the draws made before
its first timed frame.

**Commands** (0.0.10-alpha). "GPU commands" of the frame line in its four parts, per frame:
command lists (the draws with their state, uniforms and textures), memory fills (the game
clearing a buffer), display transfers and texture copies, and DMA requests. They are the
four places where the phase was already timed, so they sum to the frame line's figure. Then
the vertex data the emulation thread copied for GPU-vertex draws: KiB per frame, and the
number of vertices that is. A draw copies every vertex from the lowest index it uses to the
highest, whether it uses them or not, so a draw that picks a few vertices out of a large
mesh copies as much as one that uses them all. If "command lists" rises and falls with
vertex KiB at equal draws, that copy is a cost worth removing; if fills or transfers move,
the time is not in the draws.

**Threads** (0.0.10-alpha). The frame line only has the emulation thread's waits; this line
has what the renderer's other threads did.

- **The Vulkan worker**, per frame: the time it spent executing recorded commands, and
  inside that the time in queue submits and the time it waited for the lock a submit needs.
  The worker thread adds these up as it goes (three atomic sums) and the emulation thread
  takes them once per frame, after its wait for the worker. "In queue submits" is ending
  the command buffer, taking a fence and `vkQueueSubmit` together. A worker busy for most
  of the frame is the limit itself; a large share in submits points at the driver holding
  the submit back; a large lock wait points at the present threads, which hold that lock
  while they submit and present.
- **Unfinished submissions:** how many submissions the GPU had not finished at the end of a
  frame, read once per frame by the emulation thread and averaged. A figure that climbs
  with the wait for the worker says the GPU is behind. It counts submissions, not frames:
  Qualcomm's driver is given a submit at a pass end once more than 20 draws have continued
  an open pass since the last such submit (the count runs on across passes, so a frame of
  many short passes is submitted in parts as well), so
  its figure is naturally higher than Turnip's and the two drivers cannot be compared by
  it. On the Thor it is current with both drivers; on a device that uses timeline
  semaphores it is only as fresh as the last submit or wait.
- **The longest single wait** of each of the emulation thread's three kinds in the
  interval. The frame line's averages cannot tell one wait of 100 ms from a thousand of
  0.1 ms.
- **The present threads:** the longest time one held the submit lock across its own submit
  and `vkQueuePresentKHR`, and the longest `vkAcquireNextImageKHR`. The present threads
  raise the two figures and the emulation thread takes them once per interval. Either at
  10 ms or more is a display or driver stall on the present side.

**Builds** (0.0.10-alpha). A draw uses the ubershader exactly while its specialized
pipeline is being built, so these times set how long a cold start stalls. For specialized
pipelines, GPU-vertex ubershader pipelines and shader modules the line gives the builds
that finished in the interval: how many, the builder threads' time for them from taking a
build to finishing it, for pipelines the part of that spent waiting for the build's shader
modules, the longest single build, and the longest time a build waited in the queue before
a thread took it. Builder time is summed over threads that work in parallel, so it can
exceed the interval; a pipeline's own compile is its builder time less the wait for shader
modules. Long builds with short queue waits mean the driver's compile is slow; long queue
waits mean builds pile up behind too few or too slow threads; a large wait for shader
modules means pipeline threads sit behind the shader pool. The builder threads write the
figures (atomics) and the emulation thread takes them once per interval, one after another,
so a build that finishes at that instant can show its count in one line and its time in the
next. The first builds line of a session also covers the builds queued while the game
loaded. Builds that finish after a session's last periodic line are not logged.

The line ends with the frames over 50 ms (the same count as in the timing line), their
total time, the draws in them and how many of those used the ubershader with GPU and with
CPU vertices, and then the same three draw counts for the whole interval. If the
ubershader's share of the draws in long frames is far above its share overall, the long
frames are the ubershader's. "The whole interval" counts every draw since the last line,
also those of a frame left out of the timings.

**Stream buffers** (0.0.10-alpha). The renderer writes vertices, uniforms, lookup tables
and texture data into seven ring buffers; one that has wrapped waits for the GPU before it
reuses a part the GPU may still read. Each such wait is in the frame line's "GPU waits";
this line names the buffer: vertices and indices, uniforms, procedural texture tables,
lighting and fog tables, texture uploads, texture downloads, screen rectangles. It is
written only when a count is not zero. Counted on the emulation thread.

**Memory.** The memory line gives the GPU memory the process holds, from the driver
(`VK_EXT_memory_budget`), or the renderer's own allocations where the driver does not
report it, then the process's resident memory and the device's available memory.
From 0.0.11-alpha it also has the retired images, counted since the last memory line:
images created with memory of their own, images of destroyed surfaces retired (held
instead of freed), held images reused for a new scaled image, held images freed (after four
frames, past 192 MiB held, or when the allocator ran out), and what is held now. A game that
churns surfaces of one shape shows reused close to retired and few created; the "Claudhar
image:" lines for 256 MiB blocks should stop. Counted on the emulation thread.
Where the driver offers `VK_EXT_device_memory_report` (Qualcomm's driver on the Thor does;
it has no memory budget), the GPU figure is followed by what the driver holds for itself:
`driver holds 2700 MiB for pipelines, 310 MiB other`. The pipeline figure is the memory
per ubershader pipeline of the 0.0.10 analysis, now read directly; the driver reports each
allocation and free on whichever thread made it.

**Ubershader pipeline** (0.0.11-alpha). Written once while a game loads, where the driver
offers `VK_KHR_pipeline_executable_properties`: one more pipeline of the first ubershader
variant is compiled without the cache, and the driver's own statistics for it are logged
(`Claudhar: ubershader pipeline compiled to ...`; on Qualcomm's driver these include
registers and private memory), then how much driver memory it took and how much came back
when it was destroyed. If destroying gives the memory back, unused ubershader pipelines can
be destroyed during play; if not, only fewer or smaller ones help.

**From the first 0.0.11 run on the Thor (2026-12-09), in the next build.** The measurement
gave 24,610 KiB per ubershader pipeline, all returned on destroy, and "Scratch memory usage
per shader instance 24" for its fragment shader. So:
- Pipelines that hold driver memory and that no draw has used for 10 seconds are destroyed,
  once a second: GPU-vertex ubershader pipelines always, specialized ones where the driver
  holds 8 MiB or more for one (about 50 MiB each in Dark Moon, nothing in Xenoblade). The
  memory line ends its image counts with `; N idle pipelines destroyed` when any were.
- `Claudhar: costly pipeline:` is logged for the first 8 pipelines holding 32 MiB or more,
  with their shader ids and the driver's statistics for each stage, from a second compile
  on the builder thread.
- New surfaces take held images too (0.0.11 reused none: only rescaling did).
- `Claudhar live:` is written once a second during play: frames, speed, the second's
  slowest frame, draws, ubershader draws by vertex path, and builds in progress.
- A worker pool is stopped as a whole before its threads are joined; 0.0.11 hung at the end
  of loading once in two starts (`common/thread_worker.h`).

**Mark** (0.0.10-alpha). Written when turbo is switched on or off during a game, at the end
of the emulation thread's next frame, after the app's own `[Turbo] turbo on` or `off` line:
how far into the interval the moment is, in seconds of frame time and in frames, and the
shading line's counters as they stand. The difference between two marks, or between a mark
and the shading lines around it, is what was drawn in the marked stretch and with which
shaders; the frame count places the mark among the rows of the next seconds line. A toggle
while no game runs, while one loads, or at a game's start (which switches turbo off) writes
no mark; a toggle while paused writes it at the first frame after.

**Build threads** (0.0.10-alpha). Three lines when a game's renderer is created, one for
each pool that builds during play, written by a thread of that pool: its thread count, the
nice value that thread reads for itself, and the device's hardware threads. The pools that
only work while a game loads are not listed.

**Swapchain** (0.0.10-alpha). One line for every swapchain created: its size, image count
and present mode, with the VSync setting and the speed limit at that moment. The mode
decides whether presenting can wait for a display refresh, and the image count how many
frames can be queued before the emulation thread waits for a free one.

**Image** (0.0.10-alpha). Written only when creating or destroying an image with its memory
takes over 2 ms: what was done, the image's size, its memory in KiB, the time, and the GPU
memory in use afterwards. The allocator hands images parts of blocks of up to 256 MiB, and
a block coming or going shows in the last figure. Timed on the emulation thread, which
creates and destroys every image.

**The log files.** Since 0.0.10-alpha every process of the app writes its own file in the
data folder's `log` directory, `claudhar_<application ID>_<start date and time>.txt`, which
is never renamed; a start keeps this application's newest 8 and removes its older ones,
naming each in the new log. The build and device lines (`Azahar Version:` and the lines
after it) are written when the file is created, so every log has them. The file is flushed
whenever its queue runs empty (0.0.2-alpha), so after a crash it ends where the game
stopped. It used to be flushed only at errors.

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

### Measurements, log files and three fixes (0.0.10-alpha)

0.0.9 moved the limit: Xenoblade and Sonic are held by the emulation thread, Dark Moon by
the GPU, and what the owner feels (stalls in cold starts, long frames, slow seconds, a
slowdown looking at the sky or the ground) happens inside the 10-second averages. The six
investigations of the 0.0.9 logs found candidates for each and could prove none, because
the log does not record them. So this build changes no speed on purpose. It makes the logs
safe from each other, fixes three defects found by reading, and measures what the next
changes need to be chosen by (`docs/PROPOSAL_0.0.10.md`).

**Log files.**

- **One file per process.** Each process of the app writes
  `log/claudhar_<application ID>_<yyyy-mm-dd_hh-mm-ss>.txt` in the data folder, named with
  its local start time and never renamed
  (`claudhar_io.github.regirex.claudhar.app_2026-11-29_07-05-09.txt`). Until now every
  build on a folder wrote `azahar_log.txt` and each start renamed the last log and deleted
  the one before, which is how a Dark Moon session was lost when 0.0.7 and 0.0.9 shared a
  folder. A start keeps its own file and the 7 other files of the same application ID that
  were written last, and removes that ID's older ones, each named in the new log. It
  touches nothing else: not `azahar_log.txt` or `azahar_log.old.txt`, not crash reports,
  not another application ID's logs, not a copy with a changed name. Two starts within one
  second share a file (it is opened for appending). The native side names and prunes
  (`Common::Log::InitializeForProcess`), which is tested on the host. The app no longer
  writes `azahar_log.txt`.
- **Share Log** sends this process's file once a game has started in it, and before that
  the newest other file of this application, which is the previous start's. **The crash
  report** takes its log lines from this application's files only: the newest other than
  the running process's that was last written before this process started and within 10
  minutes of the crash.
- **The build line is in every log.** `Azahar Version:` and the device lines are written
  when the log file is created. They were written when the app started, which in the first
  process after setup was before there was a log file, so that log named no build.
- **A turbo toggle during a game writes a `Claudhar mark:` line** with the ledger's
  counters ("Counters" above), one frame after the `[Turbo]` line.

**Three defects, all in code inherited from Azahar. No log showed any of them and no
visible effect is claimed for the fixes.** The first two are below; the third, found
while tracing the second, is at the end of this section.

- **The barrier at the end of a pass named the wrong images.** When a pass ends, the
  renderer records an access barrier for its attachments (writes as an attachment, or
  image stores for a shadow pass, before later sampling and transfer reads). The images
  for it were kept beside the pass and were set to the next framebuffer's before the open
  pass was ended. So a draw to another target ended the pass with a barrier that named the
  new target's images; the new pass then held none until its second draw, so a pass of one
  draw ended by an upload, a clear, a copy, presenting or a submit got no barrier; and the
  passes of the depth-stencil blit and the texture filters never got one. The images,
  their aspects and the shadow flag are now part of the pass that is begun
  (`RenderPass` in `vk_render_manager.h`), `EndRendering` reads them from the pass it
  ends, and the blit helper names its passes' images. Dark Moon changes target 17-60
  times per frame, each time with the wrong images. Which passes begin and end is
  unchanged.
- **A draw could be recorded outside its pass.** `RasterizerVulkan::Draw` began the pass
  and then mapped the vertex and index stream buffer, for the indices of a GPU-vertex draw
  or the vertices of a CPU-vertex draw. Once that buffer has wrapped, mapping waits for
  the GPU, and if the part to reuse was written for commands not yet submitted it submits
  them first, which ends the open pass and starts a command buffer with nothing bound. An
  indexed GPU-vertex draw was then recorded outside a pass; a CPU-vertex draw also
  without its pipeline, descriptor sets and dynamic state, which had been bound before
  the map. It needs the whole 64 MiB buffer written between two submits, would not have
  counted as `skipped`, and prints as "submits" among the pass ends, which none of the 133
  frame lines of the 0.0.9 logs has. `Draw` now uploads the indices or the vertices first,
  begins the pass again if it is no longer open (one comparison per draw), and only then
  binds and records. When nothing is submitted the commands are the same as before, in
  the same order.

**Measurements.** Every one uses a timing point that existed or adds two clock reads to a
step that happens a few times per frame or less; none logs or allocates per draw. Per draw
the build adds two additions (the vertex data) and the comparison above. What each line
and figure means is under "Counters"; what each is for:

- **Each second** (`Claudhar seconds:`), with every second rated: where the time of a slow
  second goes, for Xenoblade's seconds 30-45% below their interval and the sky and ground
  report.
- **The slowest frame's make-up and frames over 20, 33 and 100 ms** (timing line): which
  phase holds the 32-50 ms frames that occur with no shader work.
- **"GPU commands" in four parts and the vertex data copied** (`Claudhar commands:`):
  whether Xenoblade's unexplained 1-2 ms per frame is in the draws, and whether it follows
  the vertex copy. Decides whether to copy only the vertices a draw uses.
- **The Vulkan worker, unfinished submissions, longest waits, the present threads**
  (`Claudhar threads:`) and the present mode (`Claudhar swapchain:`): whether the worker,
  the driver's submit, the present lock or the GPU holds a frame, for Dark Moon's worker
  wait and for the long frames. Decides whether the per-frame wait for the worker has
  room.
- **Build times per pool and the ubershader's draws in frames over 50 ms**
  (`Claudhar builds:`, `Claudhar build threads:`): how long a specialized pipeline takes
  to build during play, how long it waits for a thread and for its shader modules, and
  whether cold Dark Moon's frames of 150-590 ms are the ubershader's. Decides how to
  shorten cold-start stalls.
- **"Another target" split:** how many of Dark Moon's 17-60 target changes per frame only
  add or drop depth or colour on the same image, which is the most one pass across such
  draws could save.
- **Rare events:** image memory that takes over 2 ms to create or free
  (`Claudhar image:`), for the 256 MiB block Xenoblade frees and allocates again, and the
  stream buffer behind a wait for the GPU (`Claudhar stream buffers:`).

Values written by other threads are atomics: the worker's three sums (taken by the
emulation thread once per frame), the present threads' two maxima and the builders'
figures (taken once per interval). The two that are more than a sum, the shared maximum
and the build figures, were run under ThreadSanitizer on the host.

**Scripts.** `ledger3.py` tabulates the new lines (its tables for older logs are unchanged
byte for byte on the two 0.0.9 logs) and `--seconds` prints one row per second, with a mark
on seconds 15% or more below their interval's median. The new `results.py` prints a
session's row of `docs/device_logs/results.csv`, leaving out the first 20 seconds of every
session; it reproduces five of the ten 0.0.9 rows figure for figure and differs in the
others for the reasons in its header. `check_parsers.py` runs all the scripts over a sample log in the new
formats (`tools/claudhar/logs/testdata`).

**A third defect, found while tracing the second.** On drivers that are given a submit at
the end of a pass (Qualcomm's and ARM's), a pass that was ended from inside a submit, with
more than 20 draws counted across passes since the last such submit, began a second
submit, which was sent first with the later tick; the
outer one then followed with an empty command buffer and the earlier tick. On a timeline
semaphore that order is invalid; what followed from it with fences, which both of the
Thor's drivers use, was not traced. It is inherited and needs the same rare submit with a
pass open as the second defect, whose fix would otherwise lead straight into it on
Qualcomm's driver. `RenderManager::EndRendering` no longer flushes when a submit is what
ends the pass; the submit in progress sends that pass's commands. Not in this build: the game's own frame rate (the log counts
screen refreshes), and build figures for the stretch after a session's last 10-second line.

Checked on the host only: the build, 88 C++ tests (the frame profile, the ledger with made-up
frame times and builds, the log file names and pruning) and the scripts over the sample
log. No host test runs the Vulkan renderer, so the three fixes and the timing hooks in the
renderer were checked by the compiler and by reading. The Kotlin and JNI changes were read,
not compiled; CI builds them. Not yet run on a device.
