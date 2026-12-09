# 0.0.10-alpha on the Thor, captured live over USB (2026-12-08)

The owner played with the Thor on USB while the local session recorded Android's log
(`adb logcat -b all`), the kernel log (`adb shell dmesg`) and, once a second, the GPU's busy
percentage, clock and temperature, two CPU clocks and the device's available memory
(`thor_sampler.sh`). The raw files stay on the owner's machine in
`~/Work/claudhar-test-logs/2026-12-08`; this file keeps what they showed. Build d9ed06f
(0.0.10-alpha), turbo on, Accurate Multiplication off, SPIR-V optimizer off. Times are the
Thor's local clock (EST).

## 1. Xenoblade at 4x on Qualcomm's driver, cold cache: closed by Android for memory

- 23:13:42, the game starts: "prepared 8 ubershader variants and 112 pipelines". Available
  memory falls from 11.8 GB to 8.6 GB within the second.
- The next 20 s build 45 GPU-vertex ubershader pipelines and 108 specialized ones while the
  owner plays. Available memory falls to 4.9 GB. Android's low-memory killer closes about
  twenty background apps, then the launcher and the keyboard, and at 23:14:02 Claudhar
  ("critical pressure and device is low on memory"; 994 MB resident).
- So about 6 GB were held for Claudhar outside its resident memory, by the driver. This is
  part 6 of `2026-11-29_0.0.10_follow-up_tests.md` (about 24 MiB of device memory per
  pipeline that contains the fragment ubershader), and it ends a session: the second run,
  after the first had emptied the background, survived with 4.0 GB left after 150 s.

## 2. Xenoblade at 4x on Qualcomm's driver, second run

- 487 creations of a 1024x4096 image averaging 31.4 ms, and 487 frees averaging 9.5 ms (the
  follow-up analysis had 24.6 and 5.5 ms): 19.9 s of a 150 s session. The stall of part 1 of
  the follow-up analysis is confirmed, and costs more as memory runs low (28 to 57 ms in the
  first run).
- In Colony 9 (from about 105 s) the GPU is 92 to 95% busy at its top clock (680 MHz), at
  77 to 79 °C, while the emulation thread takes 7 to 9 ms a frame at 160-230%. The follow-up
  analysis read the town's cap as the emulation thread alone; at 4x on this driver the GPU is
  at its limit too, so less work per draw on the CPU would gain little there.

## 3. Dark Moon at 2x on Qualcomm's driver, cold cache: the device loss

- From 15 s after the game starts, the kernel logs `adreno-gen7-gmu: MISC: GPU hang detected`
  for Claudhar's Vulkan context 16 times in 27 s. Each is a GPU reset and replay; they are
  the frames of 350 ms to 1 s seen before every device loss. Then `gpu fault threshold
  exceeded 3 faults in 2000 msecs`, and Claudhar's next submit returns `ErrorDeviceLost`.
- Available memory was 4.9 GB: not memory.
- Hangs continue in intervals with no pipeline built and almost every draw on a specialized
  pipeline: not the ubershader.

## 4. Stock Azahar 2127.1 on the same driver and scene

Settings matched to Claudhar's (2x, Accurate Multiplication off, custom textures off, 3D off,
system driver, cache deleted).

- SPIR-V optimizer on (Azahar's default): Azahar crashed twice in Qualcomm's shader compiler
  (`libllvm-qgl.so`, `CreateQGLCShader`, called from `vkCreateGraphicsPipelines` on a
  pipeline worker), SIGSEGV at address 0x38, once after two GPU hangs.
- SPIR-V optimizer off, as Claudhar: Azahar reached the game and lost the device the same way
  (repeated GPU hangs, "3 faults in 2000 msecs", `ErrorDeviceLost`).

The device loss is inherited from Azahar: Qualcomm's driver either fails to compile Dark
Moon's shaders or runs what it compiled into a hang.

## 5. What it changes

- **Vertex shaders without the endless loop.** Azahar writes a subroutine with jumps as a
  switch inside `while (true)`; it is the only unbounded loop the generated vertex shaders
  have. Azahar RF (`rfandango/azahar-rf`, an Adreno-only fork) replaced it with stretches
  that follow one another where every jump goes forward (commit 26efa04). Claudhar takes the
  same layout for 0.0.11 (`glsl_shader_decompiler.cpp`); the next Dark Moon run on
  Qualcomm's driver says whether it was the cause.
- **Memory per ubershader pipeline on Qualcomm's driver** moves ahead of speed work: it
  closes sessions.
- The 2026-12-06 crash report (Dark Moon on Turnip) was Android closing the app after 4.5
  hours paused in the background, not a fault.
