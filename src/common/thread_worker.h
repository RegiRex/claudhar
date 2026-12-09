// Copyright 2020 yuzu Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>
#include <queue>

#include "common/polyfill_thread.h"
#include "common/thread.h"
#include "common/unique_function.h"

namespace Common {

template <class StateType = void>
class StatefulThreadWorker {
    static constexpr bool with_state = !std::is_same_v<StateType, void>;

    struct DummyCallable {
        int operator()(std::size_t) const noexcept {
            return 0;
        }
    };

    using Task =
        std::conditional_t<with_state, UniqueFunction<void, StateType*>, UniqueFunction<void>>;
    using StateMaker =
        std::conditional_t<with_state, std::function<StateType(std::size_t)>, DummyCallable>;

public:
    // Claudhar: `priority` lets background work, such as compiling, yield to the
    // emulation thread when they share a core.
    explicit StatefulThreadWorker(std::size_t num_workers, std::string_view name,
                                  StateMaker func = {},
                                  ThreadPriority priority = ThreadPriority::Normal)
        : workers_queued{num_workers}, thread_name{name} {
        const auto lambda = [this, func, priority](std::stop_token stop_token, std::size_t index) {
            Common::SetCurrentThreadName(thread_name.data());
            if (priority != ThreadPriority::Normal) {
                Common::SetCurrentThreadPriority(priority);
            }
            {
                [[maybe_unused]] std::conditional_t<with_state, StateType, int> state{func(index)};
                while (!stop_token.stop_requested()) {
                    Task task;
                    {
                        std::unique_lock lock{queue_mutex};
                        if (requests.empty()) {
                            wait_condition.notify_all();
                        }
                        Common::CondvarWait(condition, lock, stop_token,
                                            [this] { return !requests.empty(); });
                        if (stop_token.stop_requested()) {
                            break;
                        }
                        task = std::move(requests.front());
                        requests.pop();
                    }
                    if constexpr (with_state) {
                        task(&state);
                    } else {
                        task();
                    }
                    ++work_done;
                }
            }
            ++workers_stopped;
            wait_condition.notify_all();
        };
        threads.reserve(num_workers);
        for (std::size_t i = 0; i < num_workers; ++i) {
            threads.emplace_back(lambda, i);
        }
    }

    // Claudhar: stops every worker before any is joined. Each jthread's destructor asks its
    // own worker to stop and notifies the shared condition without the queue lock (in the
    // polyfill Android builds use). That notification also wakes the other workers, which
    // check their own stop, find it unset and go back to waiting; a worker caught between that
    // check and its wait when its own stop came missed the notification and was never
    // joined. Seen on the Thor in 0.0.11: the first of a session's six game loads hung forever,
    // with seven of the eight "Claudhar prepare" threads left. Here every stop is requested
    // first, the lock is taken once so that no worker is between its check and its wait,
    // and then all are woken: each one now finds its stop set. Called on the owner's thread.
    ~StatefulThreadWorker() {
        for (auto& thread : threads) {
            thread.request_stop();
        }
        {
            std::scoped_lock lock{queue_mutex};
        }
        condition.notify_all();
    }

    StatefulThreadWorker& operator=(const StatefulThreadWorker&) = delete;
    StatefulThreadWorker(const StatefulThreadWorker&) = delete;

    StatefulThreadWorker& operator=(StatefulThreadWorker&&) = delete;
    StatefulThreadWorker(StatefulThreadWorker&&) = delete;

    void QueueWork(Task work) {
        {
            std::unique_lock lock{queue_mutex};
            requests.emplace(std::move(work));
            ++work_scheduled;
        }
        condition.notify_one();
    }

    void WaitForRequests(std::stop_token stop_token = {}) {
        std::stop_callback callback(stop_token, [this] {
            for (auto& thread : threads) {
                thread.request_stop();
            }
        });
        std::unique_lock lock{queue_mutex};
        wait_condition.wait(lock, [this] {
            return workers_stopped >= workers_queued || work_done >= work_scheduled;
        });
    }

    /// Claudhar: drops the requests no worker has started, counting them as done, so that
    /// WaitForRequests waits only for the running ones. For work nobody needs any more, such
    /// as pipeline builds still queued when the renderer shuts down. Any thread.
    void DropPendingRequests() {
        std::scoped_lock lock{queue_mutex};
        work_done += requests.size();
        requests = {};
        wait_condition.notify_all();
    }

    const std::size_t NumWorkers() const noexcept {
        return threads.size();
    }

private:
    std::queue<Task> requests;
    std::mutex queue_mutex;
    std::condition_variable_any condition;
    std::condition_variable wait_condition;
    std::atomic<std::size_t> work_scheduled{};
    std::atomic<std::size_t> work_done{};
    std::atomic<std::size_t> workers_stopped{};
    std::atomic<std::size_t> workers_queued{};
    std::string_view thread_name;
    std::vector<std::jthread> threads;
};

using ThreadWorker = StatefulThreadWorker<>;

} // namespace Common
