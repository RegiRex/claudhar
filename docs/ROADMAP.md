# Build roadmap

The working plan from one build to the next. [PLAN.md](PLAN.md) is the original design;
this file is what is queued now and why. Results of each build's device test are in its
notes under [releases/](releases/). Last updated 2026-12-15, after the Thor test of 0.1.8.

## Goals set by the owner

- Android first. The desktop (Qt) build should keep working and get the same settings;
  publishing it comes later.
- Dark Moon in turbo: a floor of 100% at 3x internal resolution, then at 4x. 3x is close
  (lowest second 91% with Merge Render Passes on); 4x is "an incredible accomplishment".
- Xenoblade in turbo at 4x: a floor of 150%. Met in combat (162%), the open world (165%)
  and Colony 9 (167%); missed in seven seconds of the intro cutscene (lowest 123%).
- Sound follows the picture: "Enable Realtime Audio" stays off on the test device.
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

## After 0.1.9, in order

1. **Fallback vertex shading off the emulation thread.** While a specialized pipeline is
   built, the fallback's vertices are shaded on the CPU on the thread that runs the game.
   Test: the first fight of Fire Emblem on a cold cache in turbo, which falls from 500%
   to 99% for three seconds (577 ms of fallback shading in ten seconds). Options: spread
   the shading across cores, or have the GPU-vertex fallback ready sooner.
2. **Sonic's GPU command time.** 4.6 ms of each 12.3 ms frame on the emulation thread
   (Xenoblade: 1.6 ms), with about 2 texture copies and 5 blits a frame. Profile first.
3. **Xenoblade's draw area changes inside a pass**, 40-450 a frame. Cost not known;
   measure before changing anything.
4. **GPU-bound scenes**: Dark Moon's Ghost-Moon stretch and five seconds of Xenoblade's
   intro at 4x. Merge Render Passes removed the passes (24-59 a frame to 4-8) for 5-9%.
   What is left needs a look at what those frames draw.
5. **A leaner fragment fallback shader.** Needs measuring; not a requirement.

## Settings to decide

- Merge Render Passes: off by default in 0.1.8. Four games ran with it on without a wrong
  picture (Dark Moon, Fire Emblem, Xenoblade, Sonic); only Dark Moon gains. Keep it off
  by default until more games have run with it.

## Not run yet on 0.1.8

- Dark Moon at 4x, and the games at normal speed with turbo off.
