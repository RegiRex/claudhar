# Build roadmap

The working plan from one build to the next. [PLAN.md](https://github.com/RegiRex/claudhar/blob/f12cbc971/docs/PLAN.md) is the
original design, from the earlier line; this file is what is queued now and why. Results of
each build's device test are in its notes under [releases/](releases/). Last updated
2026-12-16 (night). The rebuild on Azahar RF's code runs on the branch `claude/rf-rebuild`,
from RF's `experimental` at b4888ba34. By the owner's numbering, 0.2.0 is RF's code as
Claudhar (R0) and 0.2.1 Claudhar's fixes on it: the first of R1, R2 and R3. The test
builds 0.1.11 and 0.1.12, published that night before the numbering was set, were withdrawn
for them.

## Rebuilding on Azahar RF (decided 2026-12-16)

**What the night's runs showed.** On the Thor's system driver at 4x, Dark Moon's opening
ran at 104% on average in Claudhar 0.1.10 (cold cache, GPU 99% busy, about 16 ms of GPU
work a game frame, 25 ms in the slowest stretch). Azahar RF (rfandango/azahar-rf,
333d9c782) ran the same scene on the same driver at 264-418%, its own log giving 2.3-6.2
ms of GPU work a game frame: a third to a quarter of ours, with the same layout and
filters (and right-eye rendering left on, where ours is off). The gap is in the renderer both took from
Azahar, which RF has reworked (compressed images, depth not stored when nothing reads it,
passes that do not load what a clear covers), not in shader building. RF's picture matched
ours; the owner had misremembered an error in its moon. Claudhar's picture matched a real
3DS run beside it. With RF's cache cold, though, its stand-in cannot run on the system driver (no
`VK_EXT_graphics_pipeline_library`), so RF leaves out every draw whose pipeline is not
built (`PipelineCache::BindPipeline` fails and the draw is dropped; the owner saw many go
missing) and makes small full-screen draws wait (51 waits, up to 36 ms, while it built
1,796 pipelines in 75 seconds). Claudhar dropped no draw and waited for no build in either
of its runs. RF also froze when the game was closed after that cold run (Android's "not
responding", the app at 355% CPU); logs are with the test logs of 2026-12-16. Run again
cold with RF's asynchronous shader building off, so that it drops nothing, RF made the game
wait for 368 pipelines in under a minute, 7.5 seconds of waiting in all, up to 70 ms at a
time and 13 times over 50 ms, and still ran at 209-418% between the waits.

**The decision.** Claudhar is rebuilt on RF's code: RF's renderer and features, with
Claudhar's rule on top: every draw is drawn, on every driver, and none waits for a build.
Claudhar's earlier line, on Azahar 2126.2, stays as it is: on `main` up to 0.0.10-alpha
and on `claude/wizardly-newton-14cvfa` up to 0.1.10.

**R0. RF as the base, changed only in name.** A branch from RF's `experimental` at a
pinned commit, with Claudhar's identity: application ID `io.github.regirex.claudhar.app`,
the owner's signing key and pinned certificate (so it installs over 0.1.x), the Claudhar
name, our CI workflow (APK and C++ tests), RF's update check pointed at our releases, and
our rules (CLAUDE.md, which also brings in RF's own AGENTS.md) and the docs. Our history
shares no commits with RF's (it began as a snapshot), so the branch starts from RF's
history. Measured against RF itself on the Thor, Dark Moon cold and warm, system driver
and Turnip v53: the same speed and the same dropped draws. Started 2026-12-16 on
`claude/rf-rebuild`; RF's Linux build needed one fix to compile (a header in
`core.cpp`), and RF's 129 C++ tests then passed on the PC.

**R1. No draw left out, none waited for.** RF already has an ubershader: its stand-in
fragment shader (`vk_stand_in.*`), 26 variants that read from uniforms what a draw's own
shader has built in, with full six-stage TEV, compiled once when a game starts. It is used
only where the driver has pipeline libraries and shaders are built in the background, and
shaded coarsely where the GPU can (one fragment for 4x4 pixels on Turnip); a draw it does
not know (a few rare combinations, such as a cube of shadow maps) is left out. Reading it on
2026-12-16 changed this step: rather than bring Claudhar's own ubershader (fs_ubershader,
written for Azahar 2126.2) up to RF's fragment shader generator and keep the two in step at
every merge, Claudhar takes RF's stand-in as its ubershader and makes it draw everywhere:

- **Every driver.** Without pipeline libraries (the Thor's system driver), the draw's
  vertices are shaded on the CPU, as RF already does for some draws, and drawn through the
  pass-through vertex shader with complete pipelines of the stand-in. Qualcomm's driver
  takes none of blending, depth test or culling as dynamic state (RF turns
  `VK_EXT_extended_dynamic_state` off there as broken), so a draw needs a pipeline of its
  variant with its own such state: every variant is compiled once while the game loads,
  the pipeline for a state is made the first time a draw needs it, from what the driver
  compiled for the variant, and all of them are kept in the stand-in's own driver cache,
  which every title shares, and in the title's list of pipelines, from which they are made
  while it loads in later sessions. With pipeline libraries, RF's own way stays.
- **Every place RF leaves a draw out or makes it wait:** no pipeline yet, a vertex shader
  still being written, RF's per-frame budget for shading vertices on the CPU (8 ms and
  32,000 vertices, after which RF drops the draw), the small full-screen draws RF waits
  for, and the stand-in's unknown combinations, which it learns or which get a draw path
  of their own. Building in the background is then always on.
- **Full rate by default.** The stand-in shades every pixel unless Coarse Fallback Shading
  (R2) is on; RF's cheaper lighting for GPUs that cannot shade coarsely is kept only if
  claudhar-ubershader-check, ported to compare the stand-in with RF's own shaders on the
  Thor, finds it exact.
- **Counted.** Every log shows `compile_waits` and `skipped` at 0, with RF's own counts of
  draws left out and waited for beside them.

Then the head-to-head on a cold cache against RF: speed, frames over 50 ms, and draws
dropped.

**Where R1 stands (0.2.1).** In: the stand-in on every driver; background building always
on; RF's CPU budget lifted, so a draw RF dropped over it is shaded on the CPU instead; a
draw whose vertices were shaded on the CPU waits for the stand-in's pipeline if that is
still being made, where RF left it out; every variant compiled while a game loads on
drivers without pipeline libraries, kept in one cache for every title; full rate unless
Coarse Fallback Shading is on (the setting replaces RF's Asynchronous Shaders and Stand-in
Shaders); and a `Claudhar shading` line every 600 frames with `compile_waits` (split into
the stand-in's pipelines and draws' own) and `skipped`, plus a warning at once for each of
the first sixteen frames with either. Left: on the system driver, a stand-in pipeline first
needed in play is still waited for once (counted; the driver's time for each is in the
log), until the caches have it; a draw the stand-in does not know waits for its own
pipeline (counted); the driver's report of what it compiled each variant to, taken in the
first session, decides whether many such pipelines are safe on Qualcomm's driver, which
held 24 MiB for each pipeline of a shader that spills its registers (0.0.11); and
claudhar-ubershader-check is not ported yet.

**R2. RF's shortcuts become settings.** Whatever changes what is drawn is off by default:
replaying unchanged command lists in place of drawing them (a9c956ba9) becomes "Leave Out
Repeated Work" (in 0.2.1), RF's own reduced modes for weak GPUs (half-scale targets and skipped lights
on the Adreno 610) are checked against the exactness rule, and the stand-in's coarse
shading, one fragment for a square of pixels, becomes the "Coarse Fallback Shading" setting
where the GPU can shade coarsely. Speedups that draw the same picture stay on.

**R3. What Claudhar has and RF lacks.** Per-game GPU drivers (`config/drivers.ini`; in
0.2.2, with the owner's Quick Settings page), GPU driver downloads (item 7 below), and our
log lines and test tools fitted to RF's. The owner's points of 2026-12-16:

- **Frame-rate mods on by themselves**, on by default: a game gets its mod when it starts.
  A setting turns that off, and each game's own choice stays, including no mod at all,
  since a lower base frame rate leaves more room for turbo in some games. In 0.2.1 as
  Automatic Frame-Rate Mods (General settings, and per game):
  the fastest of a game's mods that the screen can show, for a game whose own setting names
  none; on its Mods screen it is the first choice, and ticking a mod or unticking it keeps
  that game's own choice.
- **Turbo up to 1000%**: our slider (202a19883) where RF's stops at 400%, and turbo's speed
  saved under `[Renderer]`, where the native code reads it (fc82ff515); RF still saves it
  under `[Core]`. In 0.2.1.
- **Turbo that works from the first press.** In RF it only takes hold once the in-game
  menu has been opened. Its log of 2026-12-16 shows the swapchain made in Fifo mode at
  60 Hz and changed to Mailbox only with a later surface change. The RF build run that
  night (333d9c782) lacks RF's own "Fix turbo speed" (7485073bc), which makes the
  swapchain anew in Mailbox mode as soon as the speed limit crosses 100%; Claudhar's base
  (b4888ba34) has it. To be checked on the Thor with 0.2.1.
- **Realtime audio only when slow** (94a8900e9, 7f31de483): realtime audio applies only
  below full speed, so it does not hold turbo back as it did in RF's Xenoblade run. In
  0.2.1, on by default since RF turns realtime audio on by default; the desktop check box
  is left out.

Each other 0.1.x setting comes over
only if it beats RF's own way on the Thor: Shader Build Threads, Skip Images the Display
Cannot Show (RF already paces images to the VBlank), Pace Frames, Present on a Separate
Queue, Merge Render Passes, Reuse Surface Images, Prepare Before Start.

**Run-Ahead (0.2.5).** The owner asked on 2026-12-19 for run-ahead to cut input lag. RF's
own (591c55ea2 and its follow-ups) came with the merge of 097eb754f, and Claudhar uses it;
0.2.3 and 0.2.4 had only the press-to-screen timing. The owner's rule: hidden frames are
drawn in full, and leaving drawing out of them is an option, off by default (Skip Drawing
Hidden Run-Ahead Frames). Left: the first device runs, the right number of frames for each
game from the `Claudhar input` lines, and pictures read back in a hidden frame, which a
rollback can lose (`RasterizerCache::DownloadSurface` puts the memory from before the
read-back in the undo log; see [releases/0.2.5.md](releases/0.2.5.md)).

In 0.2.6 it also works with 120 FPS mods, which RF rules out: Run-Ahead with Mods, on by
default (the owner, 2026-12-28: it should work in whatever frame rate the user picks). When
RF is merged, keep `ImagePhase` and the time-based waits, which make that right.

**R4. Keeping up with RF.** RF made 189 commits in its first month apart from Azahar, about
six a day, 22,000 lines of them in the Vulkan renderer. Its `experimental` branch is merged
into ours at least once a week and before every alpha, each merge built and its host tests
run before anything else lands; our code stays in `src/claudhar/`, with `Claudhar:` marks
in RF's files, so each merge stays small. Nothing is ever pushed to rfandango/azahar-rf.

Of the queue below, RF's code already brings Bottom Screen Resolution (2), the crash and
save state fixes (3), the frame-rate and 16:9 mods without the per-game automation (6),
pipeline libraries on Turnip as its stand-in (8), dynamic resolution (9), and the cheaper
emulation thread and shader building (10). The first build of the new line is 0.2.0.

## The 3DS HOME Menu as the main menu (0.2.7, approved by the owner on 2026-12-29)

On devices with two screens Claudhar opens into the console's own HOME Menu, run from the
owner's system files. `src/claudhar/home_menu` holds the session: the library's games, which
AM shows the menu as installed titles read from their own files, and what the menu has opened.
The applet manager does not load a game the menu starts; the app starts it as from the games
list, with its settings, GPU driver and mods. HOME in such a game asks, closes it and starts
the menu again. System Settings, the eShop and five of the small buttons open Claudhar's
pages. It is woken when a dialog is closed, or started again if it stays asleep; since 0.2.8 it
starts anew after the settings, and the main screen's pages end it, with B leading back.
Since 0.2.8 each library game is also given a ticket in memory, which the menu most likely
needs to list it: the first device test showed none of the 4 games it was given.
Since 0.2.9 the menu's brightness levels set the device's brightness, only one console's version
of an application is shown, and Nimbus and Anemone3DS can be installed into it from their
projects' releases. Since 0.2.10 the console's own applications are put into a "Default Apps" folder once, in the
menu's own layout file, and the last played game fills the emulated cartridge slot. Since 0.2.11 the
menu runs in Low Latency mode and its touch lag is logged, the Save-Data Backup button is meant
to open the game's pop-up menu, and two switches of the menu's own give its top screen 16:9 and
spread its bottom screen over a higher display (`bottom_spread.h`). The icons of Claudhar's pages
are put off by the owner.
While it loads, the speed limit is off, which also shortens the 2.6 s wait for the system
modules without cutting it.

In 0.2.12 (approved by the owner on 2026-12-29, in place of Resume and Start Fresh) HOME pauses
the game and opens the menu beside it in the same emulated system, as on the console, with the
menu's own way back into the game; starting another game closes the paused one. The applet
manager already knew how; the session decides when, exchanges the picture settings and gives up
in a defined way where a game or the menu does not answer. Each HOME press also saves a state in a
slot of its own, never the user's, which is offered at the next start. The menu's screenshots
are copied to the device's pictures. Save-Data Backup opens a game's options, a play history is
kept for the Activity Log (`src/claudhar/play_history/`), and the menu's settings have a page of
their own. If games do not stand the pause, freezing both as states is
the way back.

Since 0.2.13 the bottom screen can keep the theme's shape on a higher display, and since 0.2.14
its corner buttons and lower bar reach the edges there (`vulkan_present.frag`), while the dot on
Notifications stands for a newer Claudhar alone (`news_view.h`). The icons between the corners
stay in place by the owner's choice, as they come drawn on the theme. The owner found 0.2.14 good
on the Thor and named it 0.3.0. Next are the Retroid Pocket Duo and the RG DDS.

Since 0.3.1 the menu's top screen gives the five small buttons the names of Claudhar's pages. The
menu's message files and the applets' SMDH are changed in memory as they are read
(`menu_names.h`, `menu_romfs.h`), for a menu in English; the owner's files are not touched.

Since 0.3.2 (a test build) Miiverse is the console's own again, for Pretendo's server, if Nimbus's
patch is there; the eShop opens the games list instead. The menu, Nimbus and the console's System
Settings, now reachable for linking a Pretendo Network ID, run with the console's modules for
online services (`Config::ApplyOnlineModules`).

Since 0.3.3 first-time setup has a page that sends the user to Artic Setup Tool for the menu's
files, passed over where they are there already (`HomeMenu.areFilesComplete`).

Since 0.3.4 a program on a 3DS is fetched before the display surfaces are taken
(`Apploader_Artic::Prefetch`), with each step and a Cancel button on the loading card. A request
without a byte of answer for 60 seconds ends the connection; it was waited for without an end. The
log has the time of each step, to see what the Retroid Pocket Duo's minute went into.

Since 0.3.6 the menu locks no setting: what a program takes only at its start is kept in the core
while one runs (`Config`, `while_running`) and read at the next start. Turbo belongs to the game:
it is off in the menu and comes back with Resume (`TurboHelper`). A 3DS program that jumps back to
the one that opened it gets there, or to the menu (`PrepareToDoApplicationJump`). The recompilers
give their address space back (`src/claudhar/recompiler_room`), which ran out with the console's
online modules while a Pretendo Network ID was created.

Since 0.3.7 3DS programs are told this device's battery (`BatteryWatcher`, `battery_level.h`), at
steps the owner chose; on Android it was always full and charging.

Since 0.3.8 Nintendo Network ID Settings open only after a look at whether Nimbus has moved the
console to Pretendo in full (`nimbus_check.h`), as a switch that stopped half-way shows as done in
Nimbus. What is missing is told, with a way to Nimbus.

Since 0.3.9 a console Nimbus has moved to Pretendo is registered there without a game
(`src/claudhar/friends_sign_in`): until its friends module has logged in once, Pretendo does not
know the console and refuses Miiverse. Claudhar sends the module the requests an online game does,
through a thread made in the module's own process (`ModuleCall`), and Run-Ahead waits for it. The
settings Pretendo needs are kept in `Pretendo.kt`: set with Nimbus, and looked at before Miiverse
and Nintendo Network ID Settings. Miiverse can be held for that (`HoldMiiverse`).

## Goals set by the owner

- Android first. The desktop (Qt) build should keep working and get the same settings;
  publishing it comes later.
- Dark Moon in turbo: a floor of 100% at 3x internal resolution, then at 4x. 3x is close
  (lowest second 91% with Merge Render Passes on); 4x is "an incredible accomplishment".
- Xenoblade in turbo at 4x: a floor of 150%. Met in combat (162%), the open world (165%)
  and Colony 9 (167%); missed in seven seconds of the intro cutscene (lowest 123%).
- Sound follows the picture: "Enable Realtime Audio" stays off on the test device.
- Every draw is drawn, exactly, by default. Anything that trades that for speed (Coarse
  Fallback Shading, Leave Out Unseen Work) is a setting, so stronger devices keep the
  exact path.
- Every tested build is published, and its device results go into its release notes and
  onto its GitHub release page.

## 0.1.9: the display call and the frame pacer

The 0.2.0 candidate if 0.1.8 and 0.1.9 test clean. Built on 2026-12-15 with items 1, 2 and
3 as two test settings, both off by default ("Present on a Separate Queue" and "Pace Frames
to the Display"), and item 4; run on the Thor the same night. See
[releases/0.1.9.md](releases/0.1.9.md).

What that run changed for the next build, in order: (1) in turbo the emulation thread
must not wait for a free presentation frame, since `vkQueuePresentKHR` takes a refresh a
call even in Mailbox mode: the display skips images instead, guest rendering does not;
(2) fallback vertex shading off the emulation thread; (3) the crash at start when the
second screen's surface is not there yet; (4) why the display pace restarts and comes late
as often as it does; (5) the model of the console's GPU time against Dark Moon's lab scene.

0.1.10 (2026-12-15, not yet run on a device) carries (1) as the test setting "Skip Images
the Display Cannot Show" and adds "Shader Build Threads". Found while building it: Dark
Moon in turbo at 3x is GPU-bound (99% busy), so (1) is for Xenoblade's 199% plateau, and
Dark Moon's floor needs less GPU work per frame: the long frames of a cold cache are heavy
in ubershader draws (18% against 0.4% overall), which makes a leaner fragment fallback the
next candidate. GPU-vertex ubershader pipelines cannot be made before play on a cold cache
without `VK_EXT_graphics_pipeline_library`, which the Thor's system driver lacks. See
[releases/0.1.10.md](releases/0.1.10.md).

1. **Per-screen timing of the display call in the log.** `Claudhar longest:` in 0.1.8
   showed the Vulkan worker's longest chunks (51-124 ms) to be waits for the submit lock
   while a present thread sat in `vkQueuePresentKHR`. The log needs the count, the mean
   and the spread per screen to tell how often.
2. **The renderer no longer waits behind the display call.** `vkQueuePresentKHR` is made
   outside the lock the Vulkan worker needs for its queue submits, as far as the Vulkan
   rules on queue access allow.
3. **Display-timed frame pacer.** 60 fps scenes on the Thor's 120 Hz screen show some
   frames for three refreshes instead of two.
4. **Desktop (Qt) settings** for "realtime audio only when slow" and Merge Render Passes.

Open question for this build: Xenoblade in turbo sits at exactly 199% for long stretches
(49 of about 310 measured seconds, 140 within 195-204%) with the GPU not full. 199% is
120 emulated VBlanks a second, the Thor's refresh rate, and the game presents both screens
once per game frame with each `vkQueuePresentKHR` taking up to 8.6-8.9 ms. Untested
reading: the two presents each wait for a refresh. Item 1 is there to confirm or refute
it; Colony 9 would be near 265% without that wait.

## What Azahar RF's run on the Thor showed (2026-12-16)

Azahar RF (rfandango/azahar-rf, 333d9c782) has the same kind of fallback as ours, a
"stand-in" ubershader. It makes one only with `VK_EXT_graphics_pipeline_library` and
asynchronous shader building, so on RF's built-in Turnip and not on the Thor's system
driver. It shades the stand-in once per console pixel, still leaves out draws it cannot
stand in for and GPU work it judges unseen, and makes some full-screen draws wait for
their pipeline.

The owner tried it on the Thor. RF's own log (`Roms/n3ds/log/azahar_log.txt` there) shows
that run was not yet a like-for-like test: "Async shader compilation" was off in RF's
settings, so the stand-in never ran ("asked for, not possible here") and RF stopped the
game to build every new shader; Dark Moon ran at 2x (ours at 3x) with RF's 120 FPS mod;
every session used RF's Turnip v53. Dark Moon hitched at the same moments in both apps,
most likely the moments new shaders appear: RF waited there, we drew with the ubershader.
Xenoblade would not turbo in RF until the owner turned off its realtime audio, the setting
we keep off in our tests. The owner also saw small picture errors in RF (withdrawn the
same evening: he had misremembered).

The owner's decision then: Claudhar goes on, never skipping a draw by default, and takes the
RF features below. Later that evening it became the rebuild on RF's code described above. The head-to-head with RF was planned then as: the same scene and
resolution, both caches cold, RF with async shaders on so its stand-in runs and realtime
audio off, and RF's settings opened once in the game before each run (its turbo only takes
hold after that), timed by Android itself (SurfaceFlinger's per-app frame statistics), then a round with Claudhar
on RF's Turnip.

## Next builds, in order (set by the owner on 2026-12-16)

This queue was for Claudhar on Azahar 2126.2. The rebuild on RF replaces it; its items stay
here for what RF does not bring, as listed at the end of that section. Its build numbers are
those of that plan: the rebuild's own builds are 0.2.0 on.

The 0.1.10 test ran on the system driver only (Dark Moon at 4x with Shader Build Threads at
Default and 2; see [releases/0.1.10.md](releases/0.1.10.md)) and stopped there for the
rebuild.

**0.1.11**

1. **Coarse Fallback Shading**, a setting (the owner: "a must have"). Draws on the
   ubershader are shaded once per console pixel (2x2 at 2x and 3x, 4x4 at 4x) through
   `VK_KHR_fragment_shading_rate`, which the Thor's system driver has. Only fallback draws,
   only while their own pipeline builds; every draw is still drawn. Test: Dark Moon's
   cold-cache floor at 3x. If that is not enough, RF's cheaper stand-in lighting is next.
2. **Bottom Screen Resolution** from RF (1cef3c186, 50077da16, c85ba08a4, d0dea6feb): the
   bottom screen at its own, lower scale. Dark Moon at 3x is GPU-bound.
3. **RF's crash fix for compressed games** (dc8b0fdfe) and **its save state fixes**
   (2e065be85, ab3dfda8e, 6541eb5d2, 5d11ef229, c3f4f51c1).
4. The crash at start when the second screen's surface is not there yet (0.1.9, log kept),
   if it can be made safe without a way to cause it on purpose.
5. The head-to-head with RF, set up as above.

**0.1.12**

6. **Frame-rate and 16:9 mods** from RF (890abd2c4 and its follow-ups, and the 16:9 top
   screen layout): the per-game code patches RF ships (Dark Moon 120, Fire Emblem 60, 120
   and 16:9, about 40 games), matched to a game by its code hash and turned on by
   themselves when a setting allows. A mod makes a game draw two to four times the frames,
   so each test run records whether one was on. Check where each mod comes from before
   shipping it.
7. **GPU driver downloads** on the GPU driver settings page: the releases of known driver
   repositories (RF's "Turnip for Azahar" and others the owner picks), installed in one
   tap. RF has no such feature; its Turnip is built into its app.

**0.1.13**

8. **Pipeline libraries where the driver has them**, a setting (Turnip has them, the
   Thor's system driver does not): the ubershader's half built before play and linked to
   each game vertex shader in about a millisecond, so no ubershader pipeline is built
   during play even on a cold cache, and game pipelines linked from parts.
9. **Dynamic resolution** from RF (off by default there). The owner will not use it, but
   Claudhar has none.

**Later, each measured first**

10. RF's cheaper emulation thread (it claims 15-21% less work in Xenoblade and Dark Moon
    on a Snapdragon 865) and its shader build changes (SPIR-V vertex shaders written
    directly, shorter vertex shaders, no repeated builds).
11. Fallback vertex shading off the emulation thread: Fire Emblem's first fight on a cold
    cache falls from 500% to 99% for three seconds (577 ms of fallback shading in ten).
12. Sonic's GPU command time (4.6 ms of a 12.3 ms frame), Xenoblade's 40-450 draw-area
    changes a frame inside a pass, the GPU-bound scenes, the display pace's restarts and
    late frames, and the model of the console's GPU time.
13. **Leave Out Unseen Work**, only ever opt-in and off by default: RF's rules that drop
    GPU work they judge unseen. The owner does not trust it by default. It needs the
    premier rule in CLAUDE.md amended for opt-in settings first, and its own counters,
    apart from `skipped`.

## Settings to decide

- Merge Render Passes: off by default in 0.1.8. Four games ran with it on without a wrong
  picture (Dark Moon, Fire Emblem, Xenoblade, Sonic); only Dark Moon gains. Keep it off
  by default until more games have run with it.

## Not run yet

- 0.1.10's Shader Build Threads at 8, Skip Images the Display Cannot Show, and the Turnip
  v27 and v53 rounds, dropped for the rebuild.
- The games at normal speed with turbo off.
