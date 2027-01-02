// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// See friends_sign_in.h. The order of the requests is that of Sonic & All-Stars Racing Transformed
// going online, which registered a console with Pretendo; the requests are described on 3dbrew.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include "claudhar/friends_sign_in/friends_sign_in.h"
#include "claudhar/home_menu/home_menu_session.h"
#include "claudhar/home_menu/nimbus_check.h"
#include "common/logging/log.h"
#include "common/settings.h"
#include "core/core.h"
#include "core/hle/ipc.h"
#include "core/hle/kernel/client_port.h"
#include "core/hle/kernel/event.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/process.h"
#include "core/hle/service/apt/applet_manager.h"
#include "core/hle/service/sm/sm.h"
#include "core/loader/loader.h"

namespace Claudhar::FriendsSignIn {

namespace {

// In ticks of 16.7 ms. The menu uses the connection itself about 6 s after its start.
constexpr u32 START_TICKS = 600;
constexpr u32 RETRY_TICKS = 30;
constexpr u32 ANSWER_TICKS = 600;
constexpr u32 LOGIN_TICKS = 3600;

std::atomic<Status> status{Status::Idle};
std::atomic<u32> last_error{};
std::atomic_bool retry{};
std::atomic_bool is_enabled{};

/// The friends module among the processes, if it is the console's own. Emulation thread.
std::shared_ptr<Kernel::Process> FindFriendsModule(Core::System& system) {
    constexpr u64 FRIENDS = 0x0004013000003202;
    constexpr u64 NEW_3DS = 0x20000000;
    const auto processes = system.Kernel().GetProcessList();
    const auto found = std::ranges::find_if(processes, [](const auto& process) {
        return (process->codeset->program_id & ~NEW_3DS) == FRIENDS;
    });
    return found == processes.end() ? nullptr : *found;
}

/// Opens a session with a service. False if it is not there. Emulation thread.
bool Connect(Core::System& system, ModuleCall& call, const std::string& service) {
    std::shared_ptr<Kernel::ClientPort> port;
    return system.ServiceManager().GetServicePort(&port, service).IsSuccess() &&
           call.Connect(*port);
}

} // Anonymous namespace

void SetEnabled(bool enabled) {
    is_enabled.store(enabled, std::memory_order_relaxed);
}

void Reset() {
    status = Status::Idle;
    last_error = 0;
    retry = false;
}

Status GetStatus() {
    return status.load(std::memory_order_acquire);
}

u32 LastError() {
    return last_error.load(std::memory_order_relaxed);
}

void Retry() {
    retry.store(true, std::memory_order_release);
}

bool IsRunning() {
    return GetStatus() == Status::Running;
}

bool IsSuccess(const std::vector<u32>& answer) {
    return answer.size() > 1 && static_cast<s32>(answer[1]) >= 0;
}

SignIn::SignIn(Core::System& system_) : system(system_) {
    Reset(); // The last run may have ended in the middle of it
}

SignIn::~SignIn() = default;

bool SignIn::IsWanted() {
    u64 program{};
    system.GetAppLoader().ReadProgramId(program);
    if (!Service::APT::IsHomeMenu(program) &&
        HomeMenu::PageForTitle(program) != HomeMenu::Page::Settings) {
        return false;
    }
    module = FindFriendsModule(system);
    // (With the other console type Pretendo would get to know a console that does not exist)
    return module && is_enabled.load(std::memory_order_relaxed) &&
           !Settings::values.toggle_unique_data_console_type.GetValue();
}

void SignIn::Tick() {
    ++ticks;
    ++step_ticks;
    switch (step) {
    case Step::Begin:
        if (!IsWanted()) {
            step = Step::Done;
            return;
        }
        status = Status::Running;
        step = Step::Look;
        needed = std::async(std::launch::async, [] {
            return HomeMenu::CheckNimbus() == HomeMenu::NimbusState::Finished &&
                   !HomeMenu::IsConsoleRegistered();
        });
        return;
    case Step::Look:
        if (needed.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return;
        }
        if (!needed.get()) {
            status = Status::Registered;
            step = Step::Done;
            return;
        }
        LOG_INFO(Frontend, "Claudhar: the console is not registered with Pretendo yet");
        wait_until = START_TICKS;
        step = Step::Wait;
        return;
    case Step::Wait:
        if (ticks >= wait_until) {
            result = 0;
            registered = false;
            event = system.Kernel().CreateEvent(Kernel::ResetType::OneShot, "Claudhar:SignIn");
            if (module->handle_table.Create(&event_handle, event).IsError()) {
                event_handle = 0;
            }
            connection = std::make_unique<ModuleCall>(system.Kernel(), system.Memory(), module);
            friends = std::make_unique<ModuleCall>(system.Kernel(), system.Memory(), module);
            Enter(Step::Connect);
        }
        return;
    case Step::LoggingIn:
        if (!event->ShouldWait(nullptr)) {
            event->Clear();
            Enter(Step::GetResult);
        } else if (step_ticks >= LOGIN_TICKS) {
            LOG_ERROR(Frontend, "Claudhar: the friends login did not end");
            Enter(Step::GetResult);
        }
        return;
    case Step::Done:
        if (retry.exchange(false) && GetStatus() == Status::Failed) {
            status = Status::Running;
            wait_until = ticks + RETRY_TICKS;
            step = Step::Wait;
        }
        return;
    default:
        break;
    }
    ModuleCall& call = step == Step::Connect || step == Step::Disconnect ? *connection : *friends;
    if (const auto answer = call.Receive()) {
        Take(*answer);
    } else if (step_ticks >= ANSWER_TICKS) {
        LOG_ERROR(Frontend, "Claudhar: no answer in step {}", static_cast<int>(step));
        Take({});
    }
}

void SignIn::Enter(Step next) {
    step = next;
    step_ticks = 0;
    // (A request that cannot be sent has an empty answer, which Receive gives)
    switch (step) {
    case Step::Connect:
        // The process, the event and an empty configuration
        if (Connect(system, *connection, "ac:u")) {
            connection->Send(std::array{IPC::MakeHeader(0x0004, 0, 6), IPC::CallingPidDesc(), 0U,
                                        IPC::CopyHandleDesc(1), event_handle,
                                        IPC::StaticBufferDesc(0, 1), 0U});
        }
        break;
    case Step::LogIn:
        event->Clear(); // The connection signalled it
        if (Connect(system, *friends, "frd:u")) {
            friends->Send(
                std::array{IPC::MakeHeader(0x0003, 0, 2), IPC::CopyHandleDesc(1), event_handle});
        }
        break;
    case Step::GetResult:
        friends->Send(std::array{IPC::MakeHeader(0x0023, 0, 0)});
        break;
    case Step::GetKey:
        friends->Send(std::array{IPC::MakeHeader(0x0005, 0, 0)});
        break;
    case Step::GetCode:
        friends->Send(std::array{IPC::MakeHeader(0x0027, 1, 0), result});
        break;
    case Step::LogOut:
        friends->Send(std::array{IPC::MakeHeader(0x0004, 0, 0)});
        break;
    case Step::Disconnect:
        connection->Send(std::array{IPC::MakeHeader(0x0008, 0, 4), IPC::CallingPidDesc(), 0U,
                                    IPC::CopyHandleDesc(1), event_handle});
        break;
    default:
        break;
    }
}

void SignIn::Take(const std::vector<u32>& answer) {
    const bool success = IsSuccess(answer);
    if (!success && answer.size() > 1 && result == 0 && step != Step::GetCode) {
        result = answer[1];
    }
    switch (step) {
    case Step::Connect:
        Enter(Step::LogIn);
        break;
    case Step::LogIn:
        // Without a login under way there is nothing to wait for
        Enter(success ? Step::LoggingIn : Step::GetKey);
        break;
    case Step::GetResult:
        Enter(Step::GetKey);
        break;
    case Step::GetKey:
        // The console's number with the server, zero as long as it is not registered
        registered = success && answer.size() > 2 && answer[2] != 0;
        Enter(!registered && result != 0 ? Step::GetCode : Step::LogOut);
        break;
    case Step::GetCode:
        last_error = success && answer.size() > 2 ? answer[2] : 0;
        Enter(Step::LogOut);
        break;
    case Step::LogOut:
        Enter(Step::Disconnect);
        break;
    default:
        Finish();
        break;
    }
}

void SignIn::Finish() {
    friends.reset();
    connection.reset();
    if (event_handle != 0) {
        module->handle_table.Close(event_handle);
        event_handle = 0;
    }
    event.reset();
    step = Step::Done;
    retry = false;
    if (registered || result == 0) {
        last_error = 0;
    }
    LOG_INFO(Frontend, "Claudhar: registered with Pretendo: {} (result {:08X}, error {})",
             registered, result, LastError());
    status = registered ? Status::Registered : Status::Failed;
}

} // namespace Claudhar::FriendsSignIn
