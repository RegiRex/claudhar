# Ports from newer Azahar

Claudhar is built on Azahar 2126.2. Changes taken from later Azahar versions are listed
here, with what was left out and why, so that moving to a newer Azahar later knows what is
already in. Each port is a cherry-pick that keeps the upstream author, with the conflicts
and omissions explained in its commit message.

Ported files take upstream's license header for that file (GPLv3 or later where Azahar has
relicensed it) and a notice line saying the Claudhar Project ported the change.

| Upstream change | What it does | In Claudhar | Left out |
| --- | --- | --- | --- |
| [azahar-emu/azahar#1856](https://github.com/azahar-emu/azahar/pull/1856) (`49a1e8c`, 2127.0 Alpha 4) | Android settings refactor: values live in a `CitraSettings` instance with global values and per-game overrides kept apart | 0.0.3-alpha | The FastInterp CPU interpreter switch and the Anime4K-on-Vulkan dialog, whose features 2126.2 does not have |
| [azahar-emu/azahar#2698](https://github.com/azahar-emu/azahar/pull/2698) (`cd96507`, 2127.0 Alpha 4) | Per-application settings: every `config.ini` setting can be overridden per game, from the game's long-press menu or the in-game menu | 0.0.3-alpha | The Anime4K dialog and its strings; the input-latency changes around it (OpenGL present thread, Choreographer removal); battery and turbo-hold settings |
| Shortcut relaunch fixes ([#2656](https://github.com/azahar-emu/azahar/pull/2656), [#2658](https://github.com/azahar-emu/azahar/pull/2658)) | Relaunching a running game from a home-screen shortcut, and closing a game launched from one | 0.0.3-alpha, with #2698's version of `EmulationActivity` | Nothing; they came with that file. 2126.2 set `launchedFromShortcut` but checked `launched_from_shortcut` |

Per-application settings do not cover the custom GPU driver: Azahar installs one driver
for the whole app, outside `config.ini`. Claudhar adds that itself in 0.0.4-alpha, adapted
from the owner's Uberhar build: a game's driver is picked in its Per-Application Settings
(Graphics), kept in `config/drivers.ini` and loaded just before the game starts
(`GameDrivers.kt`).

## From Azahar RF

[Azahar RF](https://github.com/rfandango/azahar-rf) is an experimental fork of Azahar for
Adreno GPUs, GPLv3 or later. Its changes are adapted, not cherry-picked: it carries its own
earlier changes that Claudhar does not have.

| Change | What it does | In Claudhar | Left out |
| --- | --- | --- | --- |
| [26efa04](https://github.com/rfandango/azahar-rf/commit/26efa043027e0dd096a1433920aaf96cb9e3be9a) by rfandango, "Vertex shaders: forward jumps without a loop and switch" | Where every jump of a vertex shader subroutine goes forward, its labels are laid out one after another instead of as a switch inside an endless loop | 0.0.11-alpha (`glsl_shader_decompiler.cpp`) | Its use of RF's bool specialization (jumps known never to be taken); Claudhar counts every jump |
| [37e5e8b](https://github.com/rfandango/azahar-rf/commit/37e5e8b880b074c3a579e946ad1eac9af6953a1e) by rfandango, "Internal resolution in steps of 0.25, as 4.5x for 1080 lines" | The internal resolution is a factor in quarter steps. A host pixel belongs to the guest pixel its centre lies in; viewports keep their fraction; copies between rectangles that differ by a host pixel are blits | 0.1.5 (`common/resolution_scale.h` taken as it is, with RF's `SurfaceScale` arithmetic added to it; the cache, the Vulkan runtime and the Android setting adapted; tests in `tests/video_core/resolution_scale.cpp`) | RF's half-scale render targets, relayout shader and multisampling, which Claudhar does not have; "Auto" keeps picking a whole factor; filtered textures use the next whole factor; the per-factor strings and their translations are kept; the Qt and libretro frontends, which Claudhar does not build, are not converted |
| [d4a9728](https://github.com/rfandango/azahar-rf/commit/d4a9728f9ee8b225b0ae90c3729e4b07c9ac9394), [1731280](https://github.com/rfandango/azahar-rf/commit/1731280a4d6112a266e00b680116303f844e7eb4), [85801af](https://github.com/rfandango/azahar-rf/commit/85801af08b569fa28c788b0cdd1b8c39a81f5c84) and part of [414db59](https://github.com/rfandango/azahar-rf/commit/414db5921f105e86b3ad21b09ddc81eab4cc6a4f) by rfandango, "Run titles that ask for it at the New 3DS's 804 MHz processor clock", "Fit the 804 MHz processor clock to what the host can deliver", "Processor clock: all that was asked for while an input movie runs", "Emulation thread: slice time at any clock" | A title that asks for 804 MHz runs its instructions at three times the Old 3DS's clock; a governor lowers that to what the host manages in real time and raises it again when there is room; parts of a tick are kept at any clock; the recompiler is given its slice in its own ticks | 0.1.6 (`core_timing.cpp/.h`, `kernel.cpp/.h`, `perf_stats.cpp/.h`, `renderer_base.cpp`, `arm_dynarmic.cpp`; tests in `tests/core/core_timing.cpp`) | RF's trace-marker experiments; the governor reads each core's idle time from a running total instead of the per-slice count that Advance clears; under turbo the governor judges against real time, so it lowers the clock only when the host cannot keep real time |
