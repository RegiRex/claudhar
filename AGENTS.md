# Claudhar development rules

These rules apply to every agent and contributor working in this repository.
The design and its phases are in [docs/PLAN.md](docs/PLAN.md).

## Premier rules

- **No shader or pipeline compile may ever be waited on during play, and no draw
  may ever be skipped.** Every draw runs once, in order. The `compile_waits` and
  `skipped` counters must stay 0 in tests and device logs; a nonzero value is a
  bug, never an acceptable slow path. Do not hide work by dropping it.
- Presentation may repeat or drop *displayed* frames for pacing; guest rendering
  never skips. Keep the two separate in counters and logs.

## Scope and hardware

- Android ARM64 only. Linux builds exist for CI tests and the probe tool.
- The Retroid Pocket Duo is the minimum target hardware; the AYN Thor is the
  primary test device. Decide on Vulkan features and thread placement from device
  probe reports, not assumptions about a chip or driver.

## Branches and builds

- Work on a `claude/` branch. Merge it into `main` when a phase's work is complete
  and its CI run is green. Never push to Azahar's repository or to `RegiRex/uberhar`.
- `.github/workflows/claudhar.yml` builds the APK as a direct download and runs the
  C++ tests. Only call a build ready when both of its jobs are green.
- Every published APK is signed with the owner's permanent key, held in the repository
  secrets `CLAUDHAR_KEYSTORE_B64` and `CLAUDHAR_KEYSTORE_PASS`; the owner keeps the only
  other copies. Its certificate is pinned in `docs/releases/signing-cert.sha256`, and the
  workflow refuses to publish an APK that carries another. Never edit that file to make a
  release pass, never keep a signing key in the Actions cache (two test keys were
  lost that way, and 0.0.8-alpha could not install over 0.0.7), and read a run's warnings
  before calling its APK ready. The application ID is `io.github.regirex.claudhar.app`;
  changing it or the key makes every installed copy refuse the update.
- Versions are `full.beta.alpha`. To publish an alpha, commit its notes as
  `docs/releases/<version>.md` (for example `docs/releases/0.0.2-alpha.md`), push the
  branch, and run the Claudhar workflow by hand on that branch with `alpha` set to the
  version. The run builds and tests the branch's newest commit and, when both jobs are
  green, publishes a GitHub prerelease with the APK and creates the tag on that commit.
  Pushing a version tag does the same; never push `--tags`, because the clone holds
  Azahar's own tags. Link files in release notes at the version tag, not `main`, which
  may not have them yet. Publish an alpha when a build is worth testing on a device; beta
  status needs device evidence, not a count of builds.

## Code

- C++20 for the core, Kotlin for the app, Vulkan only. New modules live under
  `src/claudhar/`, one directory per module. Reuse Azahar code that decides only
  *what* the 3DS does through thin adapters instead of rewriting it.
- **Comments on all written code.** Every new file starts with a purpose paragraph.
  Every function says what it does, which thread calls it and what it touches. Every
  non-obvious block says why. A change inside an Azahar file is marked `Claudhar:`
  with its reason, including why replaced behavior changed.
- **Lean code.** Stay within the module line budgets in the plan. One way to do each
  thing; no parallel experimental paths in hot loops. No per-draw allocation,
  per-pixel virtual calls or logging in hot loops.
- Format C++ with the repository's `.clang-format` and Kotlin with ktlint; no
  trailing whitespace.
- Fill a Vulkan dispatcher only through `Vulkan::InitDispatcher`, never with
  `DispatchLoaderDynamic::init` outside Azahar's Vulkan setup files: a second, different
  definition of that inline function once crashed every game. CI checks this.

## Licensing (GPL-3.0-or-later, following Azahar)

- Claudhar is distributed under GPLv3 or later (LICENSE.txt), as Azahar now is.
  Inherited files that say "GPLv2 or any later version" keep that header.
- A new file starts with:
  ```
  // Copyright <year> Claudhar Project
  // Licensed under GPLv3 or any later version
  // Refer to the LICENSE.txt file included.
  ```
- A modified Azahar file keeps its original header and adds, below it:
  `// Modified by the Claudhar Project in <year>; changes are marked "Claudhar:".`
- A change ported from a newer Azahar is cherry-picked, keeping its author. Files it
  touches take upstream's header for that file (GPLv3 or later where Azahar relicensed
  it) and a notice line naming the port, and the port is listed in
  [docs/AZAHAR_PORTS.md](docs/AZAHAR_PORTS.md) with what was left out.
- `tools/claudhar/check_license_headers.py` enforces the notices in CI. Never remove or
  change upstream copyright notices.

## Measuring

- Each change lands on its own with its measured effect. Keep it only if it helps on
  hardware. The test scenes are the Luigi's Mansion: Dark Moon opening (File 1
  reset, the title's shader cache deleted) and Fire Emblem Awakening, compared with
  stock Azahar on the same device and settings.
- Report host tests, CI results and device results separately. A green build or a
  passing host test does not show that a game runs faster or correctly.
- The owner tests with turbo, which raises the speed cap from 100% to 400%. Turbo
  intervals show how fast a game can run and how much speed a bottleneck costs, so
  include them in analysis alongside the other measures. A fall from 300% to 200% still
  leaves full speed; a fall to around 30% is a serious loss and, under turbo, suggests
  Claudhar's own processing rather than the scene's demand.
