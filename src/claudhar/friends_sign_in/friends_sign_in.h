// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Registers the emulated console with Pretendo Network's friends server, by itself. A console does
// that the first time a game goes online, and until then Pretendo does not know the console and
// refuses Miiverse (022-2402). Where Nimbus has moved the console to Pretendo and it was never
// registered, this goes online once while the 3DS HOME Menu or the console's System Settings run,
// with the requests an online game makes: the connection (ac:u) and the friends login (frd:u) of
// the console's own friends module, which talks to the server and keeps the account. A registered
// console is left alone. What comes of it is told to the frontend, which shows it where the user
// opens something that needs the registration. No account detail is logged.

#pragma once

#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "claudhar/friends_sign_in/module_call.h"
#include "common/common_types.h"

namespace Core {
class System;
}

namespace Kernel {
class Event;
class Process;
} // namespace Kernel

namespace Claudhar::FriendsSignIn {

/// What the frontend is told. The values are shared with Pretendo.kt.
enum class Status : int {
    Idle = 0,       ///< Nothing to do here: another program, no Nimbus, or a setting is against it
    Running = 1,    ///< It is looked at, or signs in
    Registered = 2, ///< The console is registered, or Nimbus did not move it to Pretendo
    Failed = 3,     ///< It did not work, see LastError
};

/// Whether the user lets the console go online outside of games (HOME Menu Online Features); off
/// until the frontend says so. Told before a program is loaded. Any thread.
void SetEnabled(bool enabled);

/// Forgets what came of the last run. Before a program is loaded, on its thread.
void Reset();

/// Any thread.
Status GetStatus();

/// The console's error code of the last failure as a number, 222402 for 022-2402; 0 if there is
/// none. Any thread.
u32 LastError();

/// Signs in again after a failure. Any thread; the next Tick begins.
void Retry();

/// Whether Claudhar's requests are on their way, which a step back in time (Run-Ahead) would
/// tear apart. Any thread.
bool IsRunning();

/// Whether an answer of the friends module is a success, by its header and result. Pure.
bool IsSuccess(const std::vector<u32>& answer);

/// The sign-in of one run of the console. All of it belongs to the emulation thread.
class SignIn {
public:
    explicit SignIn(Core::System& system);
    ~SignIn();

    /// Goes on by one tick of 16.7 ms.
    void Tick();

private:
    enum class Step {
        Begin,      ///< Nothing was looked at yet
        Look,       ///< Another thread reads the console's files
        Wait,       ///< The console gets time to start
        Connect,    ///< ac:u ConnectAsync
        LogIn,      ///< frd:u Login
        LoggingIn,  ///< The friends module talks to the server
        GetResult,  ///< frd:u GetLastResponseResult
        GetKey,     ///< frd:u GetMyFriendKey
        GetCode,    ///< frd:u ResultToErrorCode
        LogOut,     ///< frd:u Logout
        Disconnect, ///< ac:u CloseAsync
        Done,
    };

    /// Whether this run may sign in at all: the program, the settings and the friends module.
    bool IsWanted();

    /// Goes to a step and sends its request, if it has one.
    void Enter(Step next);

    /// Takes the answer to the step's request, empty if there was none in time, and goes on.
    void Take(const std::vector<u32>& answer);

    /// Lets go of all that was made for the requests and tells the frontend.
    void Finish();

    Core::System& system;
    std::shared_ptr<Kernel::Process> module; ///< The friends module
    std::unique_ptr<ModuleCall> connection;  ///< Requests to ac:u
    std::unique_ptr<ModuleCall> friends;     ///< Requests to frd:u
    std::shared_ptr<Kernel::Event> event;    ///< Signalled when a request has been carried out
    u32 event_handle{};                      ///< Its handle in the friends module
    std::future<bool> needed;                ///< What Look finds
    Step step{Step::Begin};
    u32 ticks{};      ///< Since the console started
    u32 step_ticks{}; ///< Since the step began
    u32 wait_until{}; ///< The tick at which Wait ends
    u32 result{};     ///< The first result that was an error
    bool registered{};
};

} // namespace Claudhar::FriendsSignIn
