> Note (2026-11-28): the three log scripts this file says are "not in the repo" now live in
> `tools/claudhar/logs/`. Tables made from device logs go in `docs/device_logs/`; raw logs are not kept.

> Note (2026-11-29): three statements below are out of date since 0.0.10-alpha. Device logs
> are `log/claudhar_<application ID>_<date>_<time>.txt`, one per start of the app and never
> renamed, not `azahar_log.txt` and `azahar_log.old.txt`. Background build times are logged
> again, in the `Claudhar builds:` line. And the raw 0.0.9 logs are kept, in
> `docs/device_logs/raw`. The log lines are described under Counters in
> `docs/PHASE1_UBERSHADER.md`.

# Claudhar handoff summary (2026-11-28)

Written by the cloud session for the local Claude Code session that asked for a handoff.
All work is committed and pushed on branch `claude/wizardly-newton-14cvfa` of
`RegiRex/claudhar` (HEAD `5d2c16fb6`). Nothing was changed or pushed for this handoff.

## 1. Goal

- Claudhar is a multicore rebuild of the Azahar 3DS emulator (base: Azahar 2126.2) for
  Android ARM64, Vulkan only.
- Two premier rules come before speed: never wait for a shader or pipeline compile during
  play, and never skip a draw. The log counters `compile_waits` and `skipped` must stay 0.
- Devices: the AYN Thor (Snapdragon 8 Gen 2, Adreno 740, 16 GB model; its probe reports
  15,183 MiB) is the primary test device. The Retroid Pocket Duo (Adreno 722, 8 GB, no
  Turnip driver) is the minimum target.
- The owner's current performance goals: Xenoblade Chronicles 3D consistently near full
  speed at 4x (it ran 50-75%) with more headroom at 2x; Fire Emblem Awakening without
  drops in battles; Luigi's Mansion: Dark Moon not crawling or dying in its cold start.
  Sonic & All-Stars Racing Transformed already runs well.
- The design and its phases are in `docs/PLAN.md`. Phase 0 (device probe) is done. Phase 1
  (zero-pause shading inside Azahar's Vulkan renderer) is in progress and its exit test is
  not passed. Phases 2-3 are the new core and a GPU command thread.

## 2. Repository, branch, state (verified 2026-11-28)

- GitHub: `RegiRex/claudhar`. Work branch: `claude/wizardly-newton-14cvfa` at
  `5d2c16fb654bd902d3b7db15f3052b124389bb9c`. The remote branch head equals the cloud
  clone's HEAD and the working tree is clean. Nothing is unpushed.
- `main` is at `4cd9f1f6a` (end of Phase 0). The work branch is 41 commits ahead and 0
  behind. No Phase 1 work is merged; the rule is to merge when a phase is complete and CI
  is green.
- Releases: prereleases 0.0.1-alpha to 0.0.7-alpha, tagged on the work branch. The latest
  is 0.0.7-alpha at `c36e4feae` (asset `claudhar-0.0.7-alpha-arm64.apk`). Two docs-only
  commits follow it: the project review and its correction, both 2026-11-10.
- No pull request is open; the owner has not asked for one.
- The cloud clone also has a second remote named `azahar` (`azahar-emu/azahar`), for
  reading only.

## 3. Rules (read `AGENTS.md` in the repo first; these are the ones that bite)

- Never push to Azahar's repository or to `RegiRex/uberhar`. The owner's Uberhar branch
  `uberhar/hybrid-shaders` is reference only; the owner said not to add to or overwrite it.
- Never push `--tags`: the clone holds Azahar's own tags.
- No pull request unless the owner asks.
- Every new file starts with the Claudhar GPLv3-or-later header. A modified Azahar file
  keeps its header and adds the "Modified by the Claudhar Project" line, and each change
  inside it is marked with a `Claudhar:` comment that says why.
  `tools/claudhar/check_license_headers.py` enforces this in CI.
- Comment all code. One way to do each thing; no parallel experimental paths in hot loops;
  no per-draw allocation or logging in hot loops.
- Each change lands on its own with its measured effect and is kept only if it helps on
  hardware. Report host tests, CI and device results separately.
- The cloud session kept model names out of code, docs and commit text. That was its own
  session rule, not a rule in `AGENTS.md`.
- The branch name above was the cloud session's assignment. Follow your own session's
  instructions and the owner's wishes on where to commit; `AGENTS.md` says to work on a
  `claude/` branch.

## 4. Key decisions

- Rebuild on Azahar 2126.2; reuse services, loader, Dynarmic, audio and the Android app;
  rewrite timing and rendering over the phases.
- Zero-pause shading came first, inside Azahar's renderer (a Phase 0 decision): an
  always-ready fragment ubershader (up to 16 variants, its own driver cache file),
  specialized pipelines compiled on background threads and swapped in, blend variants
  created on demand with `VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT`.
- GPU-vertex draws use the draw's own vertex shader with the fragment ubershader while the
  specialized pipeline builds. Until that pipeline exists the vertices are shaded on the
  CPU (the "CPU-vertex fallback").
- One driver pipeline cache per GPU driver per game (four kept). "Prepare graphics before
  starting" is a per-game option, off by default.
- A Testing section in settings holds ordinary per-game settings under comparison. A test
  setting is removed once a measurement settles it (Quick shader builds was removed in
  0.0.6 because it lost on both drivers).
- Alphas are published only through the CI workflow, which holds the signing key, so each
  APK installs over the last.
- The owner's correction to the review (2026-11-10): the 3D depth slider is a per-game
  trade, not waste. Do not override it in code.

## 5. Done, by version

- **0.0.1:** fragment ubershader, background specialization, draw ledger. The rules held
  on the Thor; Dark Moon was slow and crashed.
- **0.0.2:** GPU-vertex ubershader pipelines; log flushed continuously; timing line.
- **0.0.3:** per-game settings ported from Azahar 2127 (listed in `docs/AZAHAR_PORTS.md`);
  crash report on the next launch from Android's exit record; GPU memory line; speed % in
  the timing line.
- **0.0.4:** a GPU driver per game (`GameDrivers.kt`, `config/drivers.ini`).
- **0.0.5:** per-driver caches; Prepare graphics before starting; Testing section; Quick
  shader builds (test).
- **0.0.6:** leaving a game no longer freezes (queued builds are dropped, running ones are
  waited for outside the surface lock); Quick shader builds removed; GPU-vertex ubershader
  pipelines built first on four threads; Testing gained Accurate Multiplication and the
  SPIR-V optimizer; the crash report takes the crashed session's log.
- **0.0.7:** no driver cache lookup for a pipeline first seen during play; CPU vertex
  shading on the emulation thread plus three workers for draws of 64 vertices or more
  (`src/claudhar/jobs/parallel_for.*`, `PicaCore::LoadVerticesInParallel`); a
  `Claudhar frame:` log line that splits frame time
  (`src/claudhar/diagnostics/frame_profile.*`); crash reports when Android stops a game
  for any reason; process and device memory in the memory line.
- **After 0.0.7:** `docs/REVIEW_2026-11.md`, a full project review, and its correction for
  the depth slider.
- **Queued by the owner for later** (`docs/PLAN.md` section 11): export/import of a game's
  shader record between the owner's devices, and per-game hint lists shipped with Claudhar.

## 6. In progress / waiting on

- No code is in progress. The last request was the review; it is delivered and pushed.
- 0.0.7 has not been run on a device as far as the cloud session knows, and no 0.0.7 log
  has arrived. Its `Claudhar frame:` lines are the data the next decisions wait for.
- The owner has device experiments open that need no build (section 8, tier 0).

## 7. Open issues

- **Dark Moon on Qualcomm's driver, cold cache: 15% speed.** The driver takes seconds per
  pipeline with the game's vertex shaders; meanwhile CPU vertex shading took 4-8 s of
  every 10 s. In 0.0.6 the process ended 41 s in with no crash report and no error in the
  log. The cause is unknown; Android stopping it, possibly for memory, is the guess, and
  0.0.7 now reports that. Dark Moon has never been measured warm, past 80 seconds, or on
  Turnip.
- **Xenoblade:** frame time is about 5 ms + 12-14 µs per draw at 2x and about 7 ms +
  23-25 µs at 4x on Qualcomm's driver, with no shader work involved. Sonic pays about 3 µs
  per draw. The leading guess for the 4x part is render passes that are ended and resumed
  (0.0.7 counts them). There are also clusters of 50-63 ms frames of unknown cause.
- **New 3DS timing:** Azahar stores the title's 804 MHz flag but never uses it for timing,
  so Xenoblade gets an old 3DS's CPU budget. The game's own frame rate is not logged.
- **Fire Emblem's battle drops:** the only data is cold-cache (0.0.5), where they came
  with shader work. Warm behaviour is unlogged.
- **No comparison with stock Azahar** has been made, though `AGENTS.md` asks for one.
- **Hybrid mode** (the plan's mode that shades all vertices on the CPU) looks too slow for
  Dark Moon by the 0.0.6 numbers; 0.0.7's figures should settle it.
- **The Duo has no Turnip**, so Qualcomm's compile times need a software answer there. The
  candidate is a vertex shader interpreter on the GPU, to be measured with the probe tool
  first.
- **The owner's test configuration:** 3D Depth 1% with 3D display off (games run in 3D
  mode, both eyes rendered), Accurate Multiplication on (the Android default is off),
  turbo cap 400%, shader cache deleted before each test.
- **Inherited hot spots found by reading, not yet measured:** a render pass is keyed on
  the draw area and ends for uploads, copies, clears and downloads; clears run outside
  passes; every texture download waits for the GPU; the emulation thread waits for the
  Vulkan worker each frame; each draw rebuilds and hashes its fragment configuration and
  searches the texture cache; both screens are presented every refresh.
- **In Claudhar's own code:** CPU-shaded draws still expand every triangle on the
  emulation thread after the parallel shading; background build times are no longer
  logged.

## 8. Next steps, in order (details in `docs/REVIEW_2026-11.md` section 8)

- **Tier 0, the owner on the device, no build:** per game, one heavy scene at Depth 0% and
  at 1% with the overlay showing FPS and Speed; Dark Moon on Turnip from a deleted cache;
  Dark Moon with Accurate Multiplication off; Xenoblade at 4x on Turnip, and at 1x against
  2x; Xenoblade with CPU Clock Speed at 200% and 300%; one scene per game on stock Azahar.
- **When a 0.0.7 log arrives:** read the `Claudhar frame:` lines first (guest CPU, GPU
  commands, waits, render passes per frame, downloads), then pick from tier 2.
- **Tier 1, the next build:** put Depth in the Testing section and log it; log settings
  that are not at default, the game's frame rate, background build counts and times, the
  emulation thread's CPU time, core and frequency, and thermal status; add a sampling
  profiler of the emulation thread as a Testing switch.
- **Tier 2, whichever the data points at:** fold clears into pass loads, keep uploads out
  of passes, key passes on the framebuffer; remove the per-frame worker wait and the full
  GPU wait on downloads; remember the last draw's fragment configuration and textures;
  skip repeated presents without a GPU wait; draw CPU-shaded vertices with the game's
  index buffer.
- **Tier 3:** GPU command thread; New 3DS clock mode and guest cores on threads; vertex
  shader interpreter after a probe measurement; Hybrid mode only if the vertex cost
  supports it.

## 9. Practical notes

Host build and tests, as CI runs them:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENABLE_QT=OFF -DENABLE_SDL2=OFF -DENABLE_TESTS=ON -DENABLE_ROOM=OFF \
  -DENABLE_WEB_SERVICE=OFF -DENABLE_SCRIPTING=OFF -DENABLE_CUBEB=OFF \
  -DENABLE_OPENAL=OFF -DENABLE_LIBUSB=OFF -DENABLE_OPENGL=OFF \
  -DENABLE_VULKAN=ON -DENABLE_LTO=OFF
ninja -C build
ctest --test-dir build --output-on-failure -j4
python3 tools/claudhar/check_license_headers.py
python3 tools/claudhar/check_vulkan_dispatch.py build
```

- The build needs `libx11-dev libxext-dev libwayland-dev`. The ubershader pixel check in
  ctest needs a Vulkan device (lavapipe from `mesa-vulkan-drivers` is enough). Last result
  in the cloud container: 74 of 74 passed, 5 audio tests skipped as always.
- Format C++ with the repo's `.clang-format` (clang-format 18 was used) and Kotlin in
  ktlint's android_studio style.
- The Android APK could not be built in the cloud container (Google's SDK host is blocked
  there). CI builds it with NDK 27.3.13750724, platform 35, build-tools 35.0.0 and
  cmake 3.30.3. Kotlin changes were checked by reading only.
- To publish an alpha: commit `docs/releases/<version>.md`, push the branch, and run the
  "Claudhar" workflow (`.github/workflows/claudhar.yml`) by hand on that branch with input
  `alpha=<version>`. It builds, tests and, if green, publishes the prerelease and creates
  the tag. A plain push to a `claude/` branch also builds and tests.
- Device logs: `azahar_log.txt` and `azahar_log.old.txt` in the user folder's `log`
  directory; crash reports are `log/claudhar_crash_<date>.txt`. Every 10 seconds the log
  has `Claudhar shading:` (cumulative counters; take differences), `Claudhar timing:`,
  `Claudhar frame:` (0.0.7 on) and `Claudhar memory:`. Speed is frames divided by 59.83
  times the seconds. The formats are documented under Counters in
  `docs/PHASE1_UBERSHADER.md`.
- In the repo: `docs/device_reports` holds the Thor's two probe reports and two early
  crash reports. Not in the repo: the game logs the owner uploaded, and three small Python
  scripts that tabulate them. The scripts are handed over beside this file:
  - `ledger3.py <log> [--frame]`: one row per 10-second interval, one table per game
    session; `--frame` adds the table for the 0.0.7 frame line.
  - `games.py <log>...`: per interval, draws per frame, ms per frame and µs per draw, with
    each session's settings (resolution, driver, cache, depth, Accurate Multiplication).
  - `fit.py <log>...`: least-squares fit of frame time against draws per frame over steady
    intervals. It needs `games.py` in the same folder; `MIN_DRAWS=400` in the environment
    leaves out menus.

  Their results so far are recorded in `docs/PHASE1_UBERSHADER.md` (device test sections)
  and `docs/REVIEW_2026-11.md`.
- Thread code: the parallel loop's first version passed its unit tests and then hung in a
  stress run. Stress-test new thread code and run it under ThreadSanitizer before shipping.
- Where the code is: `src/claudhar/shading` (ubershader, draw ledger, pixel check),
  `src/claudhar/diagnostics`, `src/claudhar/jobs`, `src/claudhar/probe`. Claudhar's
  changes inside Azahar files are in `video_core/renderer_vulkan` (`vk_pipeline_cache`,
  `vk_graphics_pipeline`, `vk_rasterizer`, `vk_shader_disk_cache`, `vk_scheduler`,
  `vk_render_manager`, `vk_present_window`, `vk_texture_runtime`), `video_core/gpu.cpp`,
  `renderer_base.cpp`, `pica/pica_core`, and the Android app (`native.cpp`,
  `GameDrivers.kt`, `GpuDriverHelper.kt`, `CrashReport.kt`,
  `SettingsFragmentPresenter.kt`).
- Working with the owner: they test with turbo to read headroom, send logs after each
  build, and want short progress notes during long work. They have asked not to be met
  with absolutes when they bring an idea. Their depth-slider test corrected a finding in
  the review, so treat their device observations as data.
