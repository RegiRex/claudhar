// Copyright Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

// What a Run-Ahead rollback has to keep or put back

#include <filesystem>
#include <memory>
#include <sstream>
#include <string>
#include <catch2/catch_test_macros.hpp>
#include "common/archives.h"
#include "common/file_util.h"
#include "common/memory_ref.h"
#include "common/settings.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/hle/kernel/config_mem.h"
#include "core/hle/kernel/event.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/process.h"
#include "core/hle/kernel/resource_limit.h"
#include "core/hle/kernel/shared_page.h"
#include "core/hle/kernel/thread.h"
#include "core/memory.h"
#include "core/run_ahead_checkpoint_context.h"
#include "core/run_ahead_controller.h"

namespace {

template <typename T>
std::string SaveToString(const T& value) {
    std::ostringstream stream;
    {
        oarchive ar{stream};
        ar << value;
    }
    return stream.str();
}

template <typename T>
void LoadFromString(const std::string& data, T& value) {
    std::istringstream stream{data};
    iarchive ar{stream};
    ar >> value;
}

} // namespace

TEST_CASE("SharedPage is restored in place by a Run-Ahead rollback", "[core][run_ahead]") {
    Core::Timing timing(1, 100);
    SharedPage::Handler page{timing, 1'600'000'000};
    page.Set3DSlider(0.25f);
    const std::string checkpoint = SaveToString(page);
    const u64 time = page.GetSystemTimeSince2000();

    page.Set3DSlider(0.75f);
    LoadFromString(checkpoint, page);
    REQUIRE(page.GetSharedPage().sliderstate_3d == 0.25f);
    REQUIRE(page.GetSystemTimeSince2000() == time);
}

TEST_CASE("Run-Ahead rollback keeps the pages the game has mapped", "[core][run_ahead][kernel]") {
    Core::Timing timing(1, 100);
    Core::System system;
    Memory::MemorySystem memory{system};
    Kernel::KernelSystem kernel(memory, timing, [] {}, Kernel::MemoryMode::NewProd, 1);

    // Page tables survive a rollback and hold pointers to these
    auto* const shared_page = &kernel.GetSharedPageHandler();
    auto* const config_mem = &kernel.GetConfigMemHandler();
    kernel.PrepareForRunAheadRestore();
    REQUIRE(&kernel.GetSharedPageHandler() == shared_page);
    REQUIRE(&kernel.GetConfigMemHandler() == config_mem);
}

// Claudhar: closing the game's handles wakes who waits for them. A thread that waited for two
// objects was then met awake in a list of waiting threads, which ended the program.
TEST_CASE("Run-Ahead rollback takes waiting threads off what they wait for",
          "[core][run_ahead][kernel]") {
    Core::Timing timing(1, 100);
    Core::System system;
    Memory::MemorySystem memory{system};
    Kernel::KernelSystem kernel(memory, timing, [] {}, Kernel::MemoryMode::NewProd, 1);

    auto process = kernel.CreateProcess(kernel.CreateCodeSet("", 0));
    process->resource_limit =
        kernel.ResourceLimit().GetForCategory(Kernel::ResourceLimitCategory::Application);
    const auto page = std::make_shared<BufferMem>(Memory::CITRA_PAGE_SIZE);
    constexpr VAddr ENTRY = 0x00100000;
    REQUIRE(process->vm_manager
                .MapBackingMemory(ENTRY, MemoryRef{page}, Memory::CITRA_PAGE_SIZE,
                                  Kernel::MemoryState::Code)
                .Succeeded());
    auto thread = kernel.CreateThread("waits", ENTRY, 0x30, 0, 0, 0, process, false).Unwrap();

    const auto first = kernel.CreateEvent(Kernel::ResetType::OneShot, "first");
    const auto second = kernel.CreateEvent(Kernel::ResetType::OneShot, "second");
    thread->status = Kernel::ThreadStatus::WaitSynchAny;
    thread->wait_objects = {first, second};
    first->AddWaitingThread(thread);
    second->AddWaitingThread(thread);

    kernel.PrepareForRunAheadRestore();
    REQUIRE(first->GetWaitingThreads().empty());
    REQUIRE(second->GetWaitingThreads().empty());
    first->Signal();
    second->Signal();
}

TEST_CASE("Run-Ahead does not hand back a closed file", "[core][run_ahead]") {
    const std::string path =
        (std::filesystem::temp_directory_path() / "azahar_run_ahead_closed_file.tmp").string();
    Core::RunAheadCheckpointContext context;

    context.StashDiskFile(1, std::make_unique<FileUtil::IOFile>(path, "wb"));
    REQUIRE(context.TakeDiskFile(1) != nullptr);

    auto closed = std::make_unique<FileUtil::IOFile>(path, "r+b");
    REQUIRE(closed->Close());
    context.StashDiskFile(1, std::move(closed));
    REQUIRE(context.TakeDiskFile(1) == nullptr);

    FileUtil::Delete(path);
}

// Claudhar: a pause leaves the audio margin and the JIT mode in place for when Run-Ahead goes on.
// Switched off during one, the next frame boundary has to be looked at all the same, to end them.
TEST_CASE("Run-Ahead switched off during a pause is still taken down", "[core][run_ahead]") {
    const int frames_before = Settings::values.run_ahead_frames.GetValue();
    Core::System system;
    Core::RunAheadController controller{system};

    // Never on: no boundary is of interest
    Settings::values.run_ahead_frames = 0;
    controller.NoteFrameBoundary();
    CHECK_FALSE(controller.IsBoundaryPending());

    // On, and then paused at a boundary, keeping the audio margin
    Settings::values.run_ahead_frames = 1;
    controller.NoteFrameBoundary();
    CHECK(controller.IsBoundaryPending());
    controller.Disengage(/*keep_audio_margin=*/true);
    CHECK_FALSE(controller.IsBoundaryPending());

    // Off now: the boundary that takes it down has to come
    Settings::values.run_ahead_frames = 0;
    controller.NoteFrameBoundary();
    CHECK(controller.IsBoundaryPending());

    // Taken down: none after that
    controller.Reset();
    controller.NoteFrameBoundary();
    CHECK_FALSE(controller.IsBoundaryPending());

    Settings::values.run_ahead_frames = frames_before;
}
