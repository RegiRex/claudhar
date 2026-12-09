# The memory Qualcomm's driver holds for a pipeline, and three changes that remove it (2026-12-09)

0.0.11-alpha was closed by Android for memory in Xenoblade and in Dark Moon on Qualcomm's
driver. This file keeps what the live run showed, what the memory turned out to be, and what
each of three changes to how shaders are written does to it, measured on the AYN Thor
(Adreno 740, Qualcomm driver 512.676.53). The raw logs stay on the owner's machine in
`~/Work/claudhar-test-logs/2026-12-09`, with the measurements below as
`pipeline_cost_thor.csv`. Times are the Thor's local clock (EST).

## 1. 0.0.11-alpha on the Thor, captured live over USB

Build 47c4b26, turbo on, Accurate Multiplication off, SPIR-V optimizer off. The memory line's
`driver holds N MiB for pipelines` is the driver's own count (`VK_EXT_device_memory_report`).

- **One game load in six hung.** The first load of the session (Xenoblade, 01:46) logged
  "prepared 8 ubershader variants and 112 pipelines" and never finished; seven of the eight
  "Claudhar prepare" threads were left. The other five loads were fine. A worker pool's
  threads were stopped one at a time, each stop waking all of them, and one caught between
  checking its stop and going back to wait missed its wake-up; `common/thread_worker.h`
  now stops them all before joining any.
- **Xenoblade at 4x, Qualcomm's driver** (01:49 to 01:53): 178 to 292%. The driver held
  2,787 MiB for pipelines before the first frame, 6,299 MiB once the game was loaded in and
  7,912 MiB when the owner stopped, three and a half minutes in. It was not closed.
- **Dark Moon at 2x in the same process** (01:54): loading it destroyed Xenoblade's pipelines
  and the figure fell to 0, so the memory does come back. It then rose to 8,389 MiB in 55 s
  and Android's low-memory killer closed the game at 01:55:18.
- **Dark Moon at 2x in a fresh process** (01:59): 10,023 MiB after 78 s, closed by the
  low-memory killer at 02:00:37. Neither run lost the device, which 0.0.10 did after 16 GPU
  hangs in 27 s. The kernel log taken after the first of the two has one GPU hang; none was
  taken after the second.
- **Dark Moon was slow on this driver as well**: 30 to 39% in both runs, turbo on. With every
  pipeline built and no draw on the ubershader, a frame took 48 ms, of which the emulation
  thread waited 36 for the Vulkan worker; guest code took 6 and GPU commands 5.5. The same
  scene on Turnip two hours later ran at 109 to 223%.
- **Image memory**: Xenoblade created 300 to 470 images a second and Dark Moon up to 800, as
  many were retired, and none was reused (0.0.11 reused only when rescaling). Creating or
  freeing an image took over 2 ms 47 times in the first process, 0.7 s in all, where 0.0.10
  lost 20 s of a 150 s session: holding retired images for four frames ended that stall.
- **Turnip, later** (03:57): Dark Moon 109 to 223% with one second at 30%, and 17,930 draws
  shading vertices on the CPU while their pipelines were built, 1.6 s of one 10 s interval.
  Xenoblade at 4x from its recorded cache 171 to 319%. `compile_waits 0, skipped 0` in all
  runs on both drivers.

## 2. What the memory is

`tools/claudhar/pipeline_cost` builds, on the device and outside the emulator, the pipelines
a game recorded in its shader cache, and reports for each what the driver allocated for it
and the driver's statistics for each shader stage. `claudhar-vs-dump` writes a recorded
game's vertex shaders again with the current code, so a change to the generator is measured
on the recorded pipelines in a minute. Both ran with the Thor asleep.

- A pipeline normally holds 2 to 33 KiB of the driver's memory. A costly one holds a block of
  exactly 24 MiB more, or two. All of it comes back when the pipeline is destroyed.
- **First cause: a shader that runs out of registers.** The statistics give a shader's
  "Scratch memory usage per shader instance" in bytes, 0 for most. Every pipeline with a
  shader that has scratch memory holds the block, and no other does, in Dark Moon and in the
  ubershader. Two blocks go with more scratch: of Dark Moon's vertex shaders as 0.0.11
  wrote them, those reporting 328 to 496 bytes held one block, those reporting 516 to 776
  two, and three in between (376, 392, 444) two as well. The GPU has 48 half-precision
  and 48 full-precision registers; the ubershader's fragment shader used all 48 of the first
  and 24 bytes of scratch.
- **Second cause: a function the driver does not inline.** Three of Monster Hunter 4
  Ultimate's 19 recorded vertex shaders hold the block with no scratch memory. They call
  their 19 functions 116 to 132 times; the shader with the next most calls, 101, costs
  nothing. Inlining those three with `spirv-opt` removes the block.
- Neither the SPIR-V optimizer (`spirv-opt -O`) nor inlining removes the first cause: Dark
  Moon's recorded vertex shaders still hold 2,741 and 2,742 MiB after either.

## 3. The three changes

Every figure is from the Thor. Pipelines are built once each with no driver cache; the runs
of one game alternate between before and after, and repeat to within a few percent.

**The ubershader looks up its lighting tables in one loop** (a35ba9b). Seven copies of the
table lookup, one for each table, were inlined into the light loop and overflowed the
half-precision registers. One loop over the seven tables holds one copy.

| 32 variants the Thor builds | driver memory, each | scratch | half-precision registers | instructions | to create, median |
|---|---|---|---|---|---|
| 0.0.11-alpha | 24,609 to 24,611 KiB | 24 bytes | 48 | 7,431 to 7,844 | 148 to 149 ms |
| now | 26 to 28 KiB | 0 | 37 to 38 | 5,533 to 5,992 | 106 to 107 ms |

Xenoblade prepares 112 ubershader pipelines while it loads, the 2.8 GB of part 1, and built
more as it ran. On the host, `claudhar-ubershader-check --count 3000` gives the same result
lines before and after: the ubershader and the specialized shaders still agree.

**A jump on a uniform bool is decided when the vertex shader is written** (650a87a, 36e9ca5).
The 3DS has no unconditional jump; programs jump on a bool that is always set, or always
clear. Dark Moon keeps one program of 512 instructions for all its vertex shaders, with 24
entry points and 41 such jumps, 13 of them backward, to code the entry points share. Azahar
treats both ways of each jump as possible, so every one of Dark Moon's vertex shaders held
the whole program inside `while (true) switch`, 2,001 lines. The bools a program's jumps
test are now part of what tells its vertex shaders apart, and the shader is written for
their values: a jump is followed or left out. Dark Moon's shaders are 186 to 467 lines,
with no loop, no switch and no scratch memory. A program whose decided jumps go in a circle
is shaded on the CPU; none of the five games has one.

**A vertex shader's functions are inlined before the driver sees it** (3200e3a), by three
SPIRV-Tools passes in `CompileGLSL`. The SPIR-V optimizer as a whole stays off: stock Azahar
with it on crashed Qualcomm's shader compiler in Dark Moon.

| recorded pipelines | | driver memory | to create, median | to create, all |
|---|---|---|---|---|
| Luigi's Mansion: Dark Moon, 119 | as stock Azahar 2127.1 wrote them | 2,742 MiB | 404 to 420 ms | 44 to 46 s |
| | as 0.0.11-alpha wrote them | 5,047 MiB | 422 to 439 ms | 47 to 48 s |
| | now | 1 MiB | 24 to 25 ms | 2.8 to 2.9 s |
| Monster Hunter 4 Ultimate, 207 | as recorded by Claudhar | 1,875 MiB | 71 ms | 12.9 to 13.0 s |
| | now | 3 MiB | 52 ms | 9.8 to 9.9 s |
| Fire Emblem Awakening, 281 | as recorded by Claudhar | 7 MiB | 159 to 177 ms | 37 to 41 s |
| | recorded, inlined only | 7 MiB | 126 to 129 ms | 29 to 30 s |
| | now | 5 MiB | 76 to 86 ms | 18 to 20 s |
| Xenoblade Chronicles 3D, 428 | as stock Azahar 2127.1 wrote them | 4 MiB | 25 to 26 ms | 12.1 to 12.9 s |
| | recorded, inlined only | 4 MiB | 23 to 24 ms | 11.2 to 11.4 s |
| | now | 2 MiB | 13 ms | 5.9 to 6.2 s |
| Sonic & All-Stars Racing Transformed, 60 | as recorded by Claudhar | 0 MiB | 9 ms | 0.7 s |
| | now | 0 MiB | 9 ms | 0.6 s |

None of the 1,095 pipelines failed to build, before or after. "Now" keeps each game's
recorded fragment shaders and writes its vertex shaders with 36e9ca5. Dark Moon and Fire
Emblem give the same figures for every value of the bools their jumps test (Dark Moon
0x0000, 0x4000 and 0x4001; Fire Emblem 0x0000, 0x0001 and 0x8001). 0.0.11's layout without a
loop, taken from Azahar RF, cost Dark Moon more memory on this driver than the loop it
replaced; with the jumps decided Dark Moon uses neither. Xenoblade's recorded shaders are
stock Azahar's, so its row also holds every earlier change to how Claudhar writes vertex
shaders, the layout without a loop among them.

What the time to create means in play: a new pipeline's draws use the ubershader, or shade
their vertices on the CPU, until it is built, and a recorded cache is built while the game
loads. Dark Moon's 119 are built 16 times sooner.

## 4. What else changed, and what was taken out

- New surfaces take held images of the same kind (aa429b8), where 0.0.11 only held them. No
  reuse has run on a device yet; the memory line's `reused` count will show it.
- `Claudhar live:` is logged once a second, and `Claudhar: costly pipeline:` for the first 8
  pipelines holding 16 MiB or more, with the driver's statistics. None is expected now.
- aa429b8 also destroyed pipelines left unused for ten seconds. With the cause removed there
  is nothing for it to free, and it had flaws of its own; 288d257 takes it out.

## 5. What this does not show

- The emulator itself has not run with these changes on the device. The measurements build
  the recorded pipelines of five games outside it. That the picture is right, in Dark Moon
  above all, whose every vertex shader is written differently, needs a run on the device.
- The values the two games' jump bools really have in play are not in a recorded cache.
  From the programs, Dark Moon's bool 14 is always set and Fire Emblem's bool 15 always
  clear, and bool 0 is a real switch in both; every combination was measured.
- Pipelines the five recordings do not hold, and other games. The costly-pipeline log line
  names the shaders of any pipeline that still holds 16 MiB or more.
- Speed in play. Less driver memory keeps the game from being closed; it was not shown to
  make a frame faster. Dark Moon's 30 to 39% on this driver is the figure to watch: its
  vertex shaders are now a fifth of their size and spill nothing, and whether that is what
  the Vulkan worker was waiting on is not known.
