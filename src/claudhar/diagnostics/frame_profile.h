// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Where the emulation thread's frame time goes. Until Phase 2 moves work to other threads,
// that one thread runs the whole 3DS, so its frame time sets the emulation speed. The time
// is summed over each log interval and logged as averages per frame, after the draw
// ledger's timings, split into:
//   - GPU commands: the command lists, memory fills, display transfers, texture copies and
//     DMA the game asks the 3DS GPU for, which Azahar carries out when they are asked for,
//     including shading vertices on the CPU;
//   - presenting: showing the finished frame and the renderer's end-of-frame work, apart
//     from the frame limiter's sleep, which is time to spare;
//   - the rest: the guest CPU, with the kernel and the system services it calls.
// Waits inside those phases are timed too: for the host GPU to finish submitted work
// (texture downloads, full stream buffers), for the Vulkan worker thread to record the
// commands queued so far (once per frame), and for a presentation frame to render into. Render
// passes, texture uploads and downloads are counted, since on tiled phone GPUs every render
// pass loads and stores its targets, which costs more the higher the resolution. Each pass
// that ends is counted under what ended it, so a game with hundreds of passes per frame
// shows which of the renderer's steps to change. A pass ended by a draw to another
// framebuffer is counted apart when the two framebuffers share an image and differ only in
// whether the other attachment is there: a draw that neither tests nor writes depth gets a
// framebuffer without the depth image, so a game that alternates such draws with depth-tested
// ones on one colour image ends a pass at each change (Luigi's Mansion: Dark Moon had 17-60
// target changes per frame, of unknown kind).
//
// The averages of a 10-second interval hide what a player feels: one slow second, one long
// frame. So the profile also keeps (0.0.10-alpha):
//   - a table of the interval's seconds. Once a second the draw ledger has the counters
//     copied as they stand; the differences are taken only when the line is written;
//   - what the interval's slowest frame was made of, from a copy of the counters at each
//     frame's end;
//   - "GPU commands" in its four parts, which were always timed at four places;
//   - the bytes of vertex data copied for GPU-vertex draws;
//   - the longest single wait of each kind;
//   - the Vulkan worker thread's time and the submissions the GPU has not finished, which
//     the renderer hands over once per frame, and the present threads' longest times
//     (PresentTimes, below), which those threads write themselves.
//
// Everything in FrameProfile is counted on the emulation thread. A timed step costs two clock
// reads; nothing is timed per vertex or per pixel, and a draw costs a few additions.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <string>

#include "common/common_types.h"

namespace Claudhar::Diagnostics {

/// Parts of a frame. The first four together are the "GPU commands" of the log, each timed
/// where src/video_core/gpu.cpp carries that kind of request out. CpuVertices is inside
/// CommandLists and FrameLimiter inside Presenting; the summaries subtract them where needed.
enum class Phase : u8 {
    CommandLists, ///< GPU command lists: the draws with their state, uniforms and textures.
    MemoryFills,  ///< Memory fills: the game clearing a colour or depth buffer.
    Transfers,    ///< Display transfers and texture copies.
    Dma,          ///< DMA requests: copies between regions of guest memory.
    CpuVertices,
    Presenting,
    FrameLimiter,
    Count,
};

/// How many of Phase's first values are parts of "GPU commands".
inline constexpr std::size_t GPU_COMMAND_PHASES = 4;

/// What the emulation thread waits for.
enum class WaitFor : u8 {
    Gpu,
    VulkanWorker,
    PresentFrame,
    Count,
};

/// What ended a render pass. The order is the order of the names in the summary.
enum class PassEnd : u8 {
    OtherTarget, ///< The next draw goes to another framebuffer and other images.
    /// The next draw goes to another framebuffer on the same colour image with the depth image
    /// added or dropped, or on the same depth image with the colour image added or dropped.
    SameImage,
    LoadChange,  ///< Same framebuffer, but a clearing pass follows a drawing one or the reverse.
    SampledCopy, ///< A draw samples its own target, which is copied for it first.
    Clear,       ///< A memory fill cleared a texture outside a pass.
    Copy,        ///< A texture copy.
    Blit,        ///< A scaled or converting copy, a display transfer among them.
    Mipmaps,     ///< Mipmaps were generated.
    Upload,      ///< A texture was uploaded from guest memory.
    Download,    ///< A texture was downloaded to guest memory.
    NewSurface,  ///< A texture was created or rescaled.
    Submit,      ///< The command buffer was submitted to the GPU.
    Present,     ///< The frame was shown.
    Count,
};

/// The renderer's stream buffers: rings of host memory that draws and transfers write into.
/// One that has wrapped round waits for the GPU before it reuses a part the GPU may still
/// read. Such waits are counted per buffer, to name the one that stalled. The order is the
/// order of the names in the summary.
enum class Stream : u8 {
    Vertices,       ///< The vertex and index data of draws.
    Uniforms,       ///< The uniform blocks of draws.
    ProcTexTables,  ///< Lookup tables of procedural textures.
    LightingTables, ///< Lookup tables of lighting and fog.
    Uploads,        ///< Texture data on its way to the GPU.
    Downloads,      ///< Texture data on its way back to guest memory.
    Screens,        ///< The rectangles that draw the 3DS screens into the frame shown.
    Count,
};

class FrameProfile {
public:
    using Clock = std::chrono::steady_clock;

    /// Adds time to a phase. Called at the end of a timed step.
    void Add(Phase phase, Clock::duration time) {
        now.phases[static_cast<std::size_t>(phase)] += time;
    }

    /// Adds one wait and keeps the interval's longest of its kind.
    void AddWait(WaitFor what, Clock::duration time) {
        const auto index = static_cast<std::size_t>(what);
        now.waits[index] += time;
        ++now.wait_counts[index];
        longest_waits[index] = std::max(longest_waits[index], time);
    }

    /// Presenting a frame begins at `at`. Presenting is the one phase that is open when the
    /// draw ledger ends a frame (the renderer counts the frame from inside it), so its start
    /// is kept here and EndFrame can give each frame its own share.
    void BeginPresenting(Clock::time_point at) {
        presenting = true;
        presenting_since = at;
    }

    /// Presenting ends at `at`: adds what EndFrame or SkipFrame has not added already.
    void EndPresenting(Clock::time_point at) {
        if (presenting) {
            Add(Phase::Presenting, at - presenting_since);
            presenting = false;
        }
    }

    /// A render pass began; `same_target` when it draws into the same framebuffer as the
    /// pass before it, which ended for one of the reasons in PassEnd.
    void CountRenderPass(bool same_target) {
        ++now.render_passes;
        now.same_target_passes += same_target;
    }

    /// A render pass that was open ended, for `reason`.
    void CountPassEnd(PassEnd reason) {
        ++now.pass_ends[static_cast<std::size_t>(reason)];
    }

    /// A draw used another draw area than the draw before it in the same pass. Until
    /// 0.0.8-alpha that ended the pass; it is counted to show how often a game does it.
    void CountDrawAreaChange() {
        ++now.draw_area_changes;
    }

    void CountVertices(u32 count) {
        now.cpu_vertices += count;
    }

    /// A GPU-vertex draw set aside `bytes` of the vertex stream buffer and filled them from
    /// guest memory with `vertices` vertices: every one from the lowest index the draw uses
    /// to the highest, so a draw that picks a few vertices out of a large array copies as
    /// much as one that uses them all. Two additions per draw.
    void CountVertexData(u32 bytes, u32 vertices) {
        now.vertex_bytes += bytes;
        now.vertex_span += vertices;
    }

    void CountUpload() {
        ++now.uploads;
    }

    void CountDownload(u64 bytes) {
        ++now.downloads;
        now.download_bytes += bytes;
    }

    /// A Vulkan image was created with its memory: one or two for a new surface, one when a
    /// surface is rescaled or copied for a draw that samples its own target.
    void CountNewImage() {
        ++now.new_images;
    }

    /// The emulation thread waited for the GPU before reusing a part of `buffer`.
    void CountStreamStall(Stream buffer) {
        ++now.stream_stalls[static_cast<std::size_t>(buffer)];
    }

    /// The Vulkan worker thread's time since the last call: `busy` executing the commands
    /// recorded for it, and inside that `submits` in queue submits and `lock` waiting for the
    /// lock a submit needs, which the present threads hold while they submit and present.
    /// Once per frame, after the wait for the worker, when its figures are complete.
    void AddWorker(Clock::duration busy, Clock::duration submits, Clock::duration lock) {
        now.worker_busy += busy;
        now.worker_submits += submits;
        now.worker_lock += lock;
    }

    /// Submissions the GPU had not finished when the frame ended; summed, logged per frame.
    void AddUnfinishedSubmissions(u64 submissions) {
        now.unfinished_submissions += submissions;
    }

    /// The draw ledger ends a frame at `at`. The frame took `time` and ended `interval_time`
    /// into the interval, both by the ledger's clock, which leaves pauses out. Gives the
    /// frame its share of the open presenting phase, keeps what the frame was made of when
    /// it is the interval's slowest so far, and copies the counters for the next frame to be
    /// measured against. Once per frame.
    void EndFrame(Clock::time_point at, Clock::duration time, Clock::duration interval_time) {
        SplitPresenting(at);
        if (time > slowest.time) {
            slowest = SlowFrame{time, interval_time, frame_begin, now};
        }
        frame_begin = now;
    }

    /// Ends a frame that the ledger leaves out of its timings: the first one, or one that
    /// spans a pause. Its work stays in the sums, as it always has; it is never the slowest.
    void SkipFrame(Clock::time_point at) {
        SplitPresenting(at);
        frame_begin = now;
    }

    /// Ends one second of the interval: keeps the counters as they stand, with the
    /// interval's frames, frame time and draws so far (the draw ledger's figures). Called by
    /// the ledger once a second, and once more before the lines are written when frames have
    /// come since, so the seconds together are the interval. When the table is full the last
    /// entry is moved on instead, so its second covers the rest of the interval: that needs
    /// an interval much longer than ten seconds, which happens while a game draws nothing.
    void MarkSecond(u32 frames, Clock::duration frame_time, u64 draws) {
        const u32 marked = mark_count == 0 ? 0 : marks[mark_count - 1].frames;
        if (frames == marked) {
            return;
        }
        mark_count += mark_count < marks.size();
        marks[mark_count - 1] = Mark{frames, frame_time, draws, now};
    }

    /// The seconds line: for each marked second what TakeSummary averages over the interval.
    /// Call it before TakeSummary, which starts the next interval.
    [[nodiscard]] std::string SecondsSummary() const;

    /// What the interval's slowest frame was made of, for the end of the timing line.
    [[nodiscard]] std::string SlowestFrameSummary() const;

    /// The commands line: "GPU commands" of the frame line in its four parts, and the vertex
    /// data copied, per frame over `frames` frames.
    [[nodiscard]] std::string CommandsSummary(u32 frames) const;

    /// The threads line: the Vulkan worker's time per frame over `frames` frames, the
    /// submissions left unfinished, the longest single waits and the present threads' longest
    /// times, which are taken from PresentTimes and so start again there.
    [[nodiscard]] std::string TakeThreadsSummary(u32 frames) const;

    /// The stream buffers that made the emulation thread wait for the GPU, with how often;
    /// empty when none did, so that the line is only written when there is something to say.
    [[nodiscard]] std::string StallsSummary() const;

    /// One log line of averages over the `frames` frames that together took `frame_time`
    /// (the draw ledger's figures for the same interval), then starts the next interval.
    std::string TakeSummary(u32 frames, Clock::duration frame_time);

    /// Starts an interval without a summary, at the first frame, leaving out the loading.
    /// An open presenting phase stays open: its start is not a count.
    void Reset() {
        now = {};
        frame_begin = {};
        mark_count = 0;
        slowest = {};
        longest_waits = {};
    }

private:
    /// Everything counted, summed since the interval began. Only sums, so that the figures
    /// of a second or of a frame are the difference between two copies.
    struct Counters {
        std::array<Clock::duration, static_cast<std::size_t>(Phase::Count)> phases{};
        std::array<Clock::duration, static_cast<std::size_t>(WaitFor::Count)> waits{};
        std::array<u32, static_cast<std::size_t>(WaitFor::Count)> wait_counts{};
        Clock::duration worker_busy{};
        Clock::duration worker_submits{};
        Clock::duration worker_lock{};
        u64 unfinished_submissions = 0;
        u64 cpu_vertices = 0;
        u64 vertex_bytes = 0;
        u64 vertex_span = 0;
        u32 render_passes = 0;
        u32 same_target_passes = 0;
        std::array<u32, static_cast<std::size_t>(PassEnd::Count)> pass_ends{};
        u32 draw_area_changes = 0;
        u32 uploads = 0;
        u32 downloads = 0;
        u64 download_bytes = 0;
        u32 new_images = 0;
        std::array<u32, static_cast<std::size_t>(Stream::Count)> stream_stalls{};
    };

    /// The counters at the end of one second, with the ledger's figures at that moment. A
    /// second's own figures are the difference from the mark before it.
    struct Mark {
        u32 frames = 0;
        Clock::duration frame_time{};
        u64 draws = 0;
        Counters at;
    };

    /// The interval's slowest frame: its length, when in the interval it ended, and the
    /// counters at its two ends.
    struct SlowFrame {
        Clock::duration time{};
        Clock::duration ended{};
        Counters begin;
        Counters end;
    };

    /// Adds the part of an open presenting phase that lies before `at` and moves its start
    /// there, so the time up to a frame's end is counted in that frame.
    void SplitPresenting(Clock::time_point at) {
        if (presenting) {
            Add(Phase::Presenting, at - presenting_since);
            presenting_since = at;
        }
    }

    /// The four parts of "GPU commands" together.
    [[nodiscard]] static Clock::duration GpuCommands(const Counters& counters);

    /// Every counter of `end` less that of `begin`: what was counted between two copies.
    [[nodiscard]] static Counters Between(const Counters& begin, const Counters& end);

    Counters now;
    Counters frame_begin; ///< `now` as it stood when the frame before ended.
    /// A first short second, nine or ten whole ones and a last short one.
    std::array<Mark, 12> marks{};
    u32 mark_count = 0;
    SlowFrame slowest;
    std::array<Clock::duration, static_cast<std::size_t>(WaitFor::Count)> longest_waits{};
    bool presenting = false;
    Clock::time_point presenting_since{};
};

/// The emulation thread's profile. Emulation thread only.
FrameProfile& Profile();

/// Raises `longest`, a longest time kept as one atomic count of the clock's ticks, to `time`
/// unless it is already as long. Any thread: several may raise the same value at once, and
/// another may take it with an exchange that puts zero back. A take in between makes the
/// compare-exchange fail, and the next round compares with zero, so no time is lost and none
/// is put back over a longer one. The order is relaxed: nothing else depends on the value.
inline void RaiseLongest(std::atomic<FrameProfile::Clock::rep>& longest,
                         FrameProfile::Clock::duration time) {
    FrameProfile::Clock::rep seen = longest.load(std::memory_order_relaxed);
    while (seen < time.count() &&
           !longest.compare_exchange_weak(seen, time.count(), std::memory_order_relaxed)) {
    }
}

/// The longest times on the present threads, which run apart from the emulation thread: one
/// per window, taking finished frames, copying each to a swapchain image and presenting it.
/// They hold the lock that the Vulkan worker needs for its own queue submits while they
/// submit and present, so a slow present can hold the worker and, through the once-per-frame
/// wait for the worker, the emulation thread.
///
/// Written by the present threads (by the emulation thread instead when asynchronous
/// presentation is off); taken by the emulation thread once per log interval. Each value is
/// one atomic: a writer raises it with RaiseLongest, since two windows may write at once, and
/// the reader takes it with an exchange that puts zero back, so a time is reported in exactly
/// one interval.
class PresentTimes {
public:
    using Clock = FrameProfile::Clock;

    /// A present thread held the submit lock for `time`, across its queue submit and
    /// vkQueuePresentKHR.
    void NoteLockHeld(Clock::duration time) {
        RaiseLongest(longest_lock, time);
    }

    /// A present thread's vkAcquireNextImageKHR took `time`.
    void NoteAcquire(Clock::duration time) {
        RaiseLongest(longest_acquire, time);
    }

    /// The longest lock hold since the last call. Emulation thread.
    [[nodiscard]] Clock::duration TakeLongestLockHeld() {
        return Clock::duration{longest_lock.exchange(0, std::memory_order_relaxed)};
    }

    /// The longest image acquire since the last call. Emulation thread.
    [[nodiscard]] Clock::duration TakeLongestAcquire() {
        return Clock::duration{longest_acquire.exchange(0, std::memory_order_relaxed)};
    }

private:
    std::atomic<Clock::rep> longest_lock{0};
    std::atomic<Clock::rep> longest_acquire{0};
};

/// The present threads' longest times; see PresentTimes for who may call what.
PresentTimes& Presents();

/// The longest single pieces of work on the renderer's other threads, for the pauses whose
/// cause the sums per frame do not show: on Turnip on the Thor the emulation thread waited
/// 270-550 ms for the Vulkan worker a few times a minute (0.1.6) and no figure said whether
/// the worker was then recording commands, waiting for the submit lock or inside
/// vkQueueSubmit, nor whether the present thread that held the lock was in its own submit
/// or in vkQueuePresentKHR.
///
/// The worker notes each chunk of commands it executed (a few per frame), a present thread
/// each present; the emulation thread takes the summary once per log interval. One mutex,
/// held for a few assignments: the chunk's three times have to come from the same chunk.
class LongestWork {
public:
    using Clock = FrameProfile::Clock;

    /// The Vulkan worker executed a chunk of commands in `time`, of which it waited `lock`
    /// for the submit lock and spent `submit` ending its command buffer and in vkQueueSubmit.
    void NoteChunk(Clock::duration time, Clock::duration lock, Clock::duration submit) {
        std::scoped_lock guard{mutex};
        if (time > chunk) {
            chunk = time;
            chunk_lock = lock;
            chunk_submit = submit;
        }
    }

    /// A present thread spent `submit` in its queue submit and `present` in
    /// vkQueuePresentKHR, both under the submit lock.
    void NotePresent(Clock::duration submit, Clock::duration present) {
        std::scoped_lock guard{mutex};
        present_submit = std::max(present_submit, submit);
        present_call = std::max(present_call, present);
    }

    /// One line's text of the longest times since the last call, which starts them over.
    [[nodiscard]] std::string TakeSummary();

private:
    std::mutex mutex;
    Clock::duration chunk{};
    Clock::duration chunk_lock{};
    Clock::duration chunk_submit{};
    Clock::duration present_submit{};
    Clock::duration present_call{};
};

/// The process's longest work; see LongestWork for who may call what.
LongestWork& Longest();

/// Adds the time from its construction to its destruction to a phase. Emulation thread.
class ScopedPhase {
public:
    explicit ScopedPhase(Phase phase_) : phase{phase_}, start{FrameProfile::Clock::now()} {}
    ~ScopedPhase() {
        Profile().Add(phase, FrameProfile::Clock::now() - start);
    }
    ScopedPhase(const ScopedPhase&) = delete;
    ScopedPhase& operator=(const ScopedPhase&) = delete;

private:
    Phase phase;
    FrameProfile::Clock::time_point start;
};

/// Times presenting a frame, from its construction to its destruction, like ScopedPhase with
/// the same two clock reads; the profile is told when it begins because the frame is counted
/// before it ends. Emulation thread.
class ScopedPresenting {
public:
    ScopedPresenting() {
        Profile().BeginPresenting(FrameProfile::Clock::now());
    }
    ~ScopedPresenting() {
        Profile().EndPresenting(FrameProfile::Clock::now());
    }
    ScopedPresenting(const ScopedPresenting&) = delete;
    ScopedPresenting& operator=(const ScopedPresenting&) = delete;
};

/// Adds the time from its construction to its destruction as one wait. Emulation thread.
class ScopedWait {
public:
    explicit ScopedWait(WaitFor what_) : what{what_}, start{FrameProfile::Clock::now()} {}
    ~ScopedWait() {
        Profile().AddWait(what, FrameProfile::Clock::now() - start);
    }
    ScopedWait(const ScopedWait&) = delete;
    ScopedWait& operator=(const ScopedWait&) = delete;

private:
    WaitFor what;
    FrameProfile::Clock::time_point start;
};

} // namespace Claudhar::Diagnostics
