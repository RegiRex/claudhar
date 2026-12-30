# Claudhar development rules

These rules apply to every agent and contributor working in this repository. Claudhar is
built on Azahar RF (rfandango/azahar-rf, branch `experimental`), a fork of the Azahar 3DS
emulator. The plan is in [docs/ROADMAP.md](docs/ROADMAP.md). RF's own standard for runtime
heuristics, which applies whenever one of RF's heuristics is changed, is RF's AGENTS.md:

@AGENTS.md

## Premier rules

- **No shader or pipeline compile may ever be waited on during play, and no draw
  may ever be skipped.** Every draw runs once, in order. The `compile_waits` and
  `skipped` counters must stay 0 in tests and device logs; a nonzero value is a
  bug, never an acceptable slow path. Do not hide work by dropping it. The RF code this
  line starts from still leaves draws out and makes some wait for their pipelines; R1 in
  docs/ROADMAP.md is the work that ends that.
- Presentation may repeat or drop *displayed* frames for pacing; guest rendering
  never skips. Keep the two separate in counters and logs.

## Scope and hardware

- Android ARM64 only. Linux builds exist for CI tests and tools.
- The Retroid Pocket Duo is the minimum target hardware; the AYN Thor is the
  primary test device. Decide on Vulkan features and thread placement from device
  measurements, not assumptions about a chip or driver.

## Branches and builds

- Work on a `claude/` branch. Never push to Azahar's repository, to rfandango/azahar-rf
  or to `RegiRex/uberhar`. The remotes `azahar` and `rf` are fetch-only; fetch them with
  `--no-tags`. `main` holds the earlier line, built on Azahar 2126.2, as of 0.0.10-alpha;
  its later builds, 0.0.11-alpha to 0.1.10, are on `claude/wizardly-newton-14cvfa`.
- RF's `experimental` branch is checked at least once a week and before every alpha. Before
  anything of RF's is merged or ported, the owner is told, with every feature it brings, and
  it is merged only on the owner's go.
  A merge sets `tools/claudhar/rf_base.txt` to the RF commit it merged, and is built
  and its host tests run before anything else lands.
- `.github/workflows/claudhar.yml` builds the APK as a direct download and runs the
  C++ tests. Only call a build ready when both of its jobs are green. RF's own
  workflows are not kept: on this repository they would build and publish RF's way.
- Every published APK is signed with the owner's permanent key, held in the repository
  secrets `CLAUDHAR_KEYSTORE_B64` and `CLAUDHAR_KEYSTORE_PASS`; the owner keeps the only
  other copies. Its certificate is pinned in `docs/releases/signing-cert.sha256`, and the
  workflow refuses to publish an APK that carries another. Never edit that file to make a
  release pass, never keep a signing key in the Actions cache, and read a run's warnings
  before calling its APK ready. The application ID is `io.github.regirex.claudhar.app`;
  changing it or the key makes every installed copy refuse the update.
- Versions are `full.beta.alpha`. To publish an alpha, commit its notes as
  `docs/releases/<version>.md`, push the branch, and run the Claudhar workflow by hand on
  that branch with `alpha` set to the version. The run builds and tests the branch's
  newest commit and, when both jobs are green, publishes a GitHub prerelease with the APK
  (for a beta, `full.beta.0`, the latest release) and creates the tag on that commit. Never push `--tags`. Link files in release notes at
  the version tag. Publish an alpha when a build is worth testing on a device; beta status
  needs device evidence, not a count of builds.

## Code

- C++20 for the core, Kotlin for the app, Vulkan only. New modules live under
  `src/claudhar/`, one directory per module. Reuse RF's code through thin adapters
  instead of rewriting it, and keep changes inside RF's files few and small, so that
  each merge of RF stays small.
- **Comments on all written code.** Every new file starts with a purpose paragraph.
  Every function says what it does, which thread calls it and what it touches. Every
  non-obvious block says why. A change inside an RF file is marked `Claudhar:` with its
  reason, including why replaced behavior changed.
- **Lean code.** One way to do each thing; no parallel experimental paths in hot loops.
  No per-draw allocation, per-pixel virtual calls or logging in hot loops.
- Format C++ with the repository's `.clang-format` and Kotlin with ktlint; no
  trailing whitespace.
- vulkan-hpp's dispatcher is filled only in RF's Vulkan setup files (`vk_platform.cpp`,
  `vk_instance.cpp`): a second, different definition of its inline init function once
  crashed every game. CI checks this.

## Licensing (GPL-3.0-or-later, following Azahar and RF)

- Claudhar is distributed under GPLv3 or later (LICENSE.txt). Inherited files that say
  "GPLv2 or any later version" keep that header.
- A new file starts with:
  ```
  // Copyright <year> Claudhar Project
  // Licensed under GPLv3 or any later version
  // Refer to the LICENSE.txt file included.
  ```
- A modified RF file keeps its original header and adds, below it:
  `// Modified by the Claudhar Project in <year>; changes are marked "Claudhar:".`
- A change taken from Azahar or another fork that RF has not merged is cherry-picked,
  keeping its author, and listed with what was left out in `docs/PORTS.md`.
- `tools/claudhar/check_license_headers.py` enforces the notices in CI, on the files
  that differ from the RF commit in `tools/claudhar/rf_base.txt`. Never remove or change
  upstream copyright notices.

## Measuring

- Each change lands on its own with its measured effect. Keep it only if it helps on
  hardware. The test scenes are the Luigi's Mansion: Dark Moon opening (File 1 reset,
  the title's shader cache deleted) and Fire Emblem Awakening, compared with Azahar RF
  itself on the same device, driver and settings.
- Report host tests, CI results and device results separately. A green build or a
  passing host test does not show that a game runs faster or correctly.
- The owner tests with turbo, which raises the speed cap above 100%. Turbo intervals
  show how fast a game can run and how much speed a bottleneck costs, so include them in
  analysis alongside the other measures.
