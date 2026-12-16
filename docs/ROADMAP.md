# Build roadmap

The working plan from one build to the next. [PLAN.md](PLAN.md) is the original design;
this file is what is queued now and why. Results of each build's device test are in its
notes under [releases/](releases/). Last updated 2026-12-16, after going through Azahar RF
with the owner.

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
we keep off in our tests. The owner also saw small picture errors in RF.

The owner's decision: Claudhar goes on, never skipping a draw by default, and takes the RF
features below. The head-to-head with RF comes with 0.1.11: the same scene and
resolution, both caches cold, RF with async shaders on so its stand-in runs and realtime
audio off, and RF's settings opened once in the game before each run (its turbo only takes
hold after that), timed by Android itself (SurfaceFlinger's per-app frame statistics), then a round with Claudhar
on RF's Turnip.

## Next builds, in order (set by the owner on 2026-12-16)

First the 0.1.10 test, in turbo on a cold cache: Xenoblade's Colony 9 with "Skip Images
the Display Cannot Show", and Dark Moon's cutscene with "Shader Build Threads" at 2 and 8.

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
    premier rule in AGENTS.md amended for opt-in settings first, and its own counters,
    apart from `skipped`.

## Settings to decide

- Merge Render Passes: off by default in 0.1.8. Four games ran with it on without a wrong
  picture (Dark Moon, Fire Emblem, Xenoblade, Sonic); only Dark Moon gains. Keep it off
  by default until more games have run with it.

## Not run yet

- 0.1.10, all of it.
- Dark Moon at 4x, and the games at normal speed with turbo off.
