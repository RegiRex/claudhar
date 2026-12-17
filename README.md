# Claudhar

**A 3DS emulator for Android, built on Azahar RF, that draws every draw and never
pauses to build a shader, on every GPU driver.**

[Download](https://github.com/RegiRex/claudhar/releases) ·
[Report an issue](https://github.com/RegiRex/claudhar/issues) ·
[Roadmap](docs/ROADMAP.md)

> [!WARNING]
> Claudhar is being rebuilt on [Azahar RF](https://github.com/rfandango/azahar-rf)'s
> code, which ran Dark Moon's opening three to four times as fast as Claudhar 0.1.10 (built
> on Azahar 2126.2) on the same device and driver. This branch is the first step: RF's
> code under Claudhar's name. Like RF, it still leaves draws out, or makes them wait,
> while their shaders are built; making it draw every one of them with Claudhar's
> ubershader is the next step. See the [roadmap](docs/ROADMAP.md).

## Goals

Two rules come before speed:

- **No shader compilation pauses, ever.** No draw waits for a shader or pipeline to
  be built while a game runs.
- **No skipped draws, ever.** Every draw the game asks for runs exactly once, in
  order, on every driver, including a phone's own driver without pipeline libraries.

Then speed: RF's renderer, with the settings and tools Claudhar adds to it (planned:
per-game GPU drivers, frame-rate mods turned on by themselves, turbo up to 1000%). The
**Retroid Pocket Duo** is the minimum hardware targeted and the **AYN Thor** the primary
test device.

## Installing

1. Open [Releases](https://github.com/RegiRex/claudhar/releases) and download the
   `.apk` attached to the newest build. No GitHub sign-in is needed.
2. Install it on a **64-bit ARM Android device running Android 10 or newer**.
   Claudhar is a separate app (`io.github.regirex.claudhar.app`), so it installs next
   to Azahar and Azahar RF, and over any earlier Claudhar build signed with its key.
3. On first launch choose a data folder.

Every push also builds an APK on the
[workflow runs](https://github.com/RegiRex/claudhar/actions/workflows/claudhar.yml)
page (sign-in needed, kept 30 days). A build whose file name ends in `throwaway-key`
(from a fork, which cannot read the signing key) installs over no other build.

## Building

```sh
git clone --recurse-submodules https://github.com/RegiRex/claudhar.git
cd claudhar
```

- **Android:** the [workflow](.github/workflows/claudhar.yml) holds the full recipe. In
  short, with JDK 17, NDK 27.3.13750724 and CMake 3.30.3 installed, run
  `./gradlew assembleVanillaRelease` in `src/android`.
- **Linux (tests only):** configure with CMake as the workflow's `native-tests` job does,
  then run `ctest`.

## Contributing

Issues and pull requests are welcome at [RegiRex/claudhar](https://github.com/RegiRex/claudhar).
For a bug, include the build, the device and driver, the game and scene, the settings
and the log. The development rules are in [CLAUDE.md](CLAUDE.md). Claudhar is developed
with an AI assistant (Claude); Azahar does not accept AI-written contributions, so
Claudhar code must not be submitted to Azahar.

## Upstream, credits and license

Claudhar builds on **Azahar RF** by rfandango, a fork of **Azahar**, which brought
together **PabloMK7's Citra fork** and **Lime3DS**, and on the work of **Citra** and all
of their contributors. RF's [README](https://github.com/rfandango/azahar-rf#readme)
describes its features. Claudhar is an independent project; neither Azahar nor Azahar RF
supports it, so please don't report Claudhar's problems to them.

Claudhar is licensed under **GPL-3.0-or-later**, as Azahar and RF are; see
[LICENSE.txt](LICENSE.txt). Files that still say "GPLv2 or any later version" keep their
headers. RF's files that Claudhar changes add a "Modified by the Claudhar Project" notice
and mark each change `Claudhar:`. Bundled dependencies in `externals/` keep their own
licenses.
