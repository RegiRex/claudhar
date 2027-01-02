// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// A request from Claudhar itself to a service, also to one of the console's own system modules,
// which only answer threads of the emulated console. A thread is made for each request in the
// process of such a module: it waits for the answer from its first moment on, as if it had just
// sent the request, and once answered it runs a single instruction, the module's own call to end
// a thread. So nothing of the console's code is changed, and none of it waits for Claudhar.

#pragma once

#include <memory>
#include <optional>
#include <span>
#include <vector>
#include "common/common_types.h"

namespace Memory {
class MemorySystem;
}

namespace Kernel {
class ClientPort;
class ClientSession;
class KernelSystem;
class Process;
class Thread;
} // namespace Kernel

namespace Claudhar::FriendsSignIn {

/// Returns the offset of the instruction that ends a thread (svc 0x09, as ARM code) in a program's
/// code, or nothing where there is none. Pure; any thread.
std::optional<u32> FindExitThread(std::span<const u8> code);

/// One request at a time on one session. All of it belongs to the emulation thread, outside of
/// any system call of the console's.
class ModuleCall {
public:
    /// `process` is the module in whose name the requests are sent.
    ModuleCall(Kernel::KernelSystem& kernel, Memory::MemorySystem& memory,
               std::shared_ptr<Kernel::Process> process);
    ~ModuleCall();

    /// Opens a session with the service of this port. False if it takes no more sessions.
    bool Connect(Kernel::ClientPort& port);

    /// Sends a request, its header first. False if that could not be done.
    bool Send(std::span<const u32> words);

    /// The answer, its header first, or nothing while there is none. An answer that is not one to
    /// the last request is given as an empty list.
    std::optional<std::vector<u32>> Receive();

private:
    Kernel::KernelSystem& kernel;
    Memory::MemorySystem& memory;
    std::shared_ptr<Kernel::Process> process;
    std::shared_ptr<Kernel::ClientSession> session;
    std::shared_ptr<Kernel::Thread> thread; ///< The one that waits for the answer
    std::optional<u32> exit_address;        ///< Of the instruction that ends it
    u32 command{};                          ///< The last request's number
};

} // namespace Claudhar::FriendsSignIn
