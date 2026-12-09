# claudhar-pipeline-cost

Measures, on a device, what graphics pipelines cost its GPU driver: the driver memory each
one holds, how long it takes to create, and the driver's own statistics for each compiled
shader stage. It runs from `adb shell` without the emulator or a game.

It exists because Qualcomm's driver held about 24 MiB for every fragment-ubershader
pipeline and about 50 MiB for each of one game's pipelines on the AYN Thor (0.0.11-alpha),
which ran two games out of memory. What a shader must avoid to cost nothing can only be
found by compiling variants on that driver, and a full emulator build for each try is too
slow.

## Build

The "Pipeline cost tool" workflow builds it for ARM64 Android whenever these files change
and keeps it as the download `claudhar-pipeline-cost-arm64`. With an Android NDK at hand,
`build_android.sh` does the same. On Linux, for a check of a manifest against the desktop
driver:

    clang++ -std=c++20 -O2 -I externals/vulkan-headers/include \
        tools/claudhar/pipeline_cost/pipeline_cost.cpp -o claudhar-pipeline-cost -lvulkan

## What to measure

A manifest names one pipeline per line, with its SPIR-V files; `pipeline_cost.cpp`
describes the format and the options. Two things write one:

- The host test of the ubershader, for the pipelines the renderer prepares before play:

      CLAUDHAR_UBERSHADER_DUMP=<folder> build/bin/Release/tests "[fs_ubershader]"

  It also prints the hash that the renderer puts in the name of its ubershader pipeline
  cache file, so a dump can be matched with what a device compiled.
- `extract_cache.py`, for the pipelines a game used, from its shader cache in the user
  folder's `shaders/vulkan/transferable`. Those shaders are the game's own code: keep them
  out of the repository.

`extract_cache.py` also copies out each vertex program and its configuration. The host
tool `claudhar-vs-dump` (`src/claudhar/shading/vs_dump.cpp`, built with the tests) reads
them and writes every vertex shader of the folder again with the build's own generator:

    build/bin/Release/claudhar-vs-dump [--bools HEX] <folder>

The folder's manifest then measures what this build would hand the driver for that game,
which is how a change to the generator is judged on a game's real programs in seconds.
`--bools` gives the uniform bools of the draws, which the generator decides a program's
jumps with; a cache written before 0.0.12-alpha does not hold them. The tool prints which
bools the title's jumps test.

## Run

    adb push claudhar-pipeline-cost /data/local/tmp/
    adb push <folder> /data/local/tmp/cost
    adb shell /data/local/tmp/claudhar-pipeline-cost /data/local/tmp/cost/manifest.txt

The output is tab-separated. A `pipe` line gives a pipeline's result code, creation time
and, where the driver reports its memory (VK_EXT_device_memory_report), the KiB it holds
that the driver counts as a pipeline's, the KiB of any other kind, the KiB it tied to that
pipeline's handle, and the KiB that came back when the pipeline was destroyed. `stat` lines
give each stage's statistics. The custom Turnip drivers an app can load are not visible
from `adb shell`; this measures the device's own driver.
