# 2026-12-10, 00:33-00:45 (UTC-5): Sonic on Turnip, 0.0.10 against 0.0.11 and 0.1.1

Sonic & All-Stars Racing Transformed, the same race each time, Turnip v27.0.0-R1, 4x,
turbo up to 400%, played by the owner and watched over adb. Each build was installed from
its published APK, one after the other (0.0.10 after an uninstall, the others over it), so
the Thor was at a similar temperature (GPU 42 C at the first start, 64 C at the last).

| Build | Race, 10-second windows (median) | Seconds under 100% | Frames over 50 ms | Vulkan worker wait per frame | Of the worker's time, waiting for the submit lock |
|---|---|---|---|---|---|
| 0.0.10-alpha | 117-141% (131%) | 13 of 159 | 21 | 0.6-1.8 ms | 0.6-1.0 ms |
| 0.0.11-alpha | 116-131% (125%) | 12 of 129 | 18 | 0.55-1.06 ms | 0.2-0.6 ms |
| 0.1.1 | 102-127% (118%) | 21 of 129 | 18 | 1.5-3.2 ms | 1.4-2.5 ms |
| 0.1.2, vertex shaders not inlined (01:24) | 105-131% (120%) | 17 of 139 | 5 | 2.3-3.9 ms | 2.0-3.6 ms |
| 0.1.3, new surfaces create their images (02:38, cache deleted) | 119-135% (130%) | 10 of 119 | 20 | 0.9-1.2 ms | 0.5-0.8 ms |

The same race on 0.1.1 the evening before gave 118% too
([0.1.1 runs](2026-12-09_0.1.1_thor_four_games.md)).

- The guest CPU and the recording of GPU commands cost the same in all three (6-7 ms and
  5-6 ms a frame). What grew is the Vulkan worker's wait for the submit lock, which the
  present thread holds across its queue submit and vkQueuePresentKHR. The GPU was 99% busy
  in all three, so the likely cause is more GPU work per frame, which makes presenting
  take longer.
- Of what 0.1.0 (tested as 0.0.12-alpha) changed, two things touch what Sonic draws: vertex
  shaders inlined by SPIRV-Tools before the driver sees them (3200e3a), and surfaces taking
  held images. Sonic has no jumps on uniform bools (650a87a measured it unchanged) and
  draws nothing with the ubershader.
- The inlining was made for Qualcomm's driver. 0.1.2 made it a setting, off on Turnip by
  default: the race was as slow, so the inlining is not the cause, and 0.1.3 drops the
  setting again.
- Sonic makes and throws away about 1,000 surfaces a second. 0.0.11 created an image for
  each (9,570 created and 0 reused in 10 s); 0.1.1 and 0.1.2 took nearly all from held
  images (10,516 reused, 11 created in 10 s). 0.1.3 creates them again (9,164 created,
  0 reused in 10 s) and races as fast as 0.0.10: taking held images for new surfaces was
  the cause. ScaleUp keeps taking held images.
- But Xenoblade on Qualcomm's driver (open world, 4x, cache deleted, 02:40, GPU at 73 C at
  the start) fell to a median of 186% on 0.1.3 from 226% on 0.1.1. It makes about 250
  surfaces a second; created again, its 256x1024 images took about 10 ms each to destroy
  and its 1024x4096 ones 33 ms to create on the emulation thread (358 such lines in two
  minutes), where 0.1.1 took held ones (about 3,500 reused and 24 created in 10 s).
- 0.1.4 takes held images for new surfaces on Qualcomm's own driver and not on others, by
  default, with a setting under Testing to force either way on any driver.
