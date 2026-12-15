// Copyright 2019 yuzu Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <utility>
#include "common/alignment.h"
#include "common/common_funcs.h"
#include "common/polyfill_thread.h"
#include "video_core/renderer_vulkan/vk_master_semaphore.h"
#include "video_core/renderer_vulkan/vk_resource_pool.h"

namespace Vulkan {

enum class StateFlags {
    AllDirty = 0,
    Pipeline = 1 << 0,
    DescriptorSets = 1 << 1,
};
DECLARE_ENUM_FLAG_OPERATORS(StateFlags)

class Instance;

/// The scheduler abstracts command buffer and fence management with an interface that's able to do
/// OpenGL-like operations on Vulkan command buffers.
class Scheduler {
public:
    explicit Scheduler(const Instance& instance);
    ~Scheduler();

    /// Sends the current execution context to the GPU.
    void Flush(vk::Semaphore signal = nullptr, vk::Semaphore wait = nullptr);

    /// Sends the current execution context to the GPU and waits for it to complete.
    void Finish(vk::Semaphore signal = nullptr, vk::Semaphore wait = nullptr);

    /// Waits for the worker thread to finish executing everything. After this function returns it's
    /// safe to touch worker resources.
    void WaitWorker();

    /// Waits for the given tick to trigger on the GPU.
    /// Claudhar: returns whether it had to wait, so a caller can count its real waits (the
    /// stream buffers do) without asking for the GPU's tick a second time.
    bool Wait(u64 tick);

    /// Sends currently recorded work to the worker thread.
    void DispatchWork();

    /// Records the command to the current chunk.
    template <typename T>
    void Record(T&& command) {
        if (chunk->Record(command)) {
            return;
        }
        DispatchWork();
        (void)chunk->Record(command);
    }

    /// Marks the provided state as non dirty
    void MarkStateNonDirty(StateFlags flag) noexcept {
        state |= flag;
    }

    /// Marks the provided state as dirty
    void MakeDirty(StateFlags flag) noexcept {
        state &= ~flag;
    }

    /// Returns true if the state is dirty
    [[nodiscard]] bool IsStateDirty(StateFlags flag) const noexcept {
        return False(state & flag);
    }

    /// Registers a callback to perform on queue submission.
    void RegisterOnSubmit(std::function<void()>&& func) {
        on_submit = std::move(func);
    }

    /// Registers a callback to perform on queue submission.
    void RegisterOnDispatch(std::function<void()>&& func) {
        on_dispatch = std::move(func);
    }

    /// Returns the current command buffer tick.
    [[nodiscard]] u64 CurrentTick() const noexcept {
        return master_semaphore->CurrentTick();
    }

    /// Returns true when a tick has been triggered by the GPU.
    [[nodiscard]] bool IsFree(u64 tick) const noexcept {
        return master_semaphore->IsFree(tick);
    }

    /// Returns the master timeline semaphore.
    [[nodiscard]] MasterSemaphore* GetMasterSemaphore() noexcept {
        return master_semaphore.get();
    }

    /// Claudhar: the worker thread's time since the last call, for the frame profile.
    struct WorkerTimes {
        std::chrono::nanoseconds busy;    ///< Executing recorded chunks, the rest included.
        std::chrono::nanoseconds submits; ///< Ending a command buffer and vkQueueSubmit.
        std::chrono::nanoseconds lock;    ///< Waiting for submit_mutex before a submit.
    };

    /// Claudhar: takes the worker thread's times and starts them again at zero. Called by
    /// the emulation thread once per frame, after WaitWorker, when the worker has added
    /// everything the frame recorded. Each is one exchange, so no time is lost or counted
    /// twice whenever it is called.
    [[nodiscard]] WorkerTimes TakeWorkerTimes() noexcept {
        const auto take = [](std::atomic<s64>& time) {
            return std::chrono::nanoseconds{time.exchange(0, std::memory_order_relaxed)};
        };
        return {take(worker_busy_ns), take(worker_submit_ns), take(worker_lock_ns)};
    }

    /// Claudhar: submissions sent to the GPU that it is not known to have finished. Ticks
    /// up to CurrentTick() - 1 have been handed to a submit. With fences (every Qualcomm and
    /// Turnip driver, where timeline semaphores are not used) a thread of the master
    /// semaphore raises the known tick as each fence signals, so the count is current; with
    /// a timeline semaphore it is as old as the last submit or wait, which refresh it. Any
    /// thread; reads two atomics.
    [[nodiscard]] u64 UnfinishedSubmissions() const noexcept {
        const u64 submitted = master_semaphore->CurrentTick() - 1;
        const u64 finished = master_semaphore->KnownGpuTick();
        return submitted > finished ? submitted - finished : 0;
    }

    std::mutex submit_mutex;

private:
    class Command {
    public:
        virtual ~Command() = default;

        virtual void Execute(vk::CommandBuffer cmdbuf) const = 0;

        Command* GetNext() const {
            return next;
        }

        void SetNext(Command* next_) {
            next = next_;
        }

    private:
        Command* next = nullptr;
    };

    template <typename T>
    class TypedCommand final : public Command {
    public:
        explicit TypedCommand(T&& command_) : command{std::move(command_)} {}
        ~TypedCommand() override = default;

        TypedCommand(TypedCommand&&) = delete;
        TypedCommand& operator=(TypedCommand&&) = delete;

        void Execute(vk::CommandBuffer cmdbuf) const override {
            command(cmdbuf);
        }

    private:
        T command;
    };

    class CommandChunk final {
    public:
        void ExecuteAll(vk::CommandBuffer cmdbuf);

        template <typename T>
        bool Record(T& command) {
            using FuncType = TypedCommand<T>;
            static_assert(sizeof(FuncType) < sizeof(data), "Lambda is too large");

            recorded_counts++;
            command_offset = Common::AlignUp(command_offset, alignof(FuncType));
            if (command_offset > sizeof(data) - sizeof(FuncType)) {
                return false;
            }
            Command* const current_last = last;
            last = new (data.data() + command_offset) FuncType(std::move(command));

            if (current_last) {
                current_last->SetNext(last);
            } else {
                first = last;
            }
            command_offset += sizeof(FuncType);
            return true;
        }

        void MarkSubmit() {
            submit = true;
        }

        bool Empty() const {
            return recorded_counts == 0;
        }

        bool HasSubmit() const {
            return submit;
        }

    private:
        Command* first = nullptr;
        Command* last = nullptr;

        std::size_t recorded_counts = 0;
        std::size_t command_offset = 0;
        bool submit = false;
        alignas(std::max_align_t) std::array<u8, 0x8000> data{};
    };

private:
    void WorkerThread(std::stop_token stop_token);

    void AllocateWorkerCommandBuffers();

    void SubmitExecution(vk::Semaphore signal_semaphore, vk::Semaphore wait_semaphore);

    void AcquireNewChunk();

private:
    std::unique_ptr<MasterSemaphore> master_semaphore;
    CommandPool command_pool;
    std::unique_ptr<CommandChunk> chunk;
    std::queue<std::unique_ptr<CommandChunk>> work_queue;
    std::vector<std::unique_ptr<CommandChunk>> chunk_reserve;
    vk::CommandBuffer current_cmdbuf;
    StateFlags state{};
    std::function<void()> on_submit;
    std::function<void()> on_dispatch;
    std::mutex execution_mutex;
    std::mutex reserve_mutex;
    std::mutex queue_mutex;
    std::condition_variable_any event_cv;
    // Claudhar: written by the worker thread with fetch_add, taken by the emulation thread
    // in TakeWorkerTimes. Relaxed order: they are sums read once per frame, and WaitWorker's
    // locks already put the worker's additions before the read. Declared before the thread
    // so that they outlive it.
    std::atomic<s64> worker_busy_ns{0};
    std::atomic<s64> worker_submit_ns{0};
    std::atomic<s64> worker_lock_ns{0};
    // Claudhar: the lock wait and submit time of the chunk being executed; only the thread
    // that executes chunks touches them.
    s64 chunk_lock_ns = 0;
    s64 chunk_submit_ns = 0;
    std::jthread worker_thread;
    bool use_worker_thread;
};

} // namespace Vulkan
