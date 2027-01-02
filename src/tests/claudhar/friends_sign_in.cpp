// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Claudhar's own requests to a console's system module: one arrives at a server as a program's
// would, the answer comes back, and the thread made for it ends at the module's own call. The
// server is played by the test, in the place of the friends module.

#include <array>
#include <cstring>
#include <catch2/catch_test_macros.hpp>
#include "claudhar/friends_sign_in/friends_sign_in.h"
#include "claudhar/friends_sign_in/module_call.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/hle/ipc.h"
#include "core/hle/kernel/client_port.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/process.h"
#include "core/hle/kernel/resource_limit.h"
#include "core/hle/kernel/server_port.h"
#include "core/hle/kernel/server_session.h"
#include "core/hle/kernel/thread.h"
#include "core/memory.h"

using namespace Claudhar::FriendsSignIn;

TEST_CASE("The end of a thread is found in a module's code", "[core][friends_sign_in]") {
    std::array<u32, 4> code{0xE12FFF1E, 0xEF000032, 0xEF000009, 0xE12FFF1E};
    const auto bytes = [&code] {
        return std::span{reinterpret_cast<const u8*>(code.data()), sizeof(code)};
    };
    REQUIRE(FindExitThread(bytes()) == 8);
    code[2] = 0xEF00000A;
    REQUIRE_FALSE(FindExitThread(bytes()));
    REQUIRE_FALSE(FindExitThread({}));
}

TEST_CASE("An answer's result says whether it is a success", "[core][friends_sign_in]") {
    REQUIRE(IsSuccess({0x00030040, 0}));
    REQUIRE_FALSE(IsSuccess({0x00030040, 0xC8A06402}));
    REQUIRE_FALSE(IsSuccess({0x00030040}));
    REQUIRE_FALSE(IsSuccess({}));
}

TEST_CASE("A request reaches a module and its answer comes back", "[core][friends_sign_in]") {
    Core::Timing timing(1, 100);
    Core::System system;
    Memory::MemorySystem memory{system};
    Kernel::KernelSystem kernel(memory, timing, [] {}, Kernel::MemoryMode::NewProd, 1);

    constexpr VAddr CODE = 0x00100000;
    auto process = kernel.CreateProcess(kernel.CreateCodeSet("friends", 0x0004013000003202));
    process->resource_limit =
        kernel.ResourceLimit().GetForCategory(Kernel::ResourceLimitCategory::Other);
    auto code = std::make_shared<BufferMem>(Memory::CITRA_PAGE_SIZE);
    const u32 exit_thread = 0xEF000009;
    std::memcpy(code->GetPtr() + 0x40, &exit_thread, sizeof(u32));
    REQUIRE(process->vm_manager
                .MapBackingMemory(CODE, MemoryRef{code}, static_cast<u32>(code->GetSize()),
                                  Kernel::MemoryState::Code)
                .Succeeded());
    process->codeset->CodeSegment() = {.offset = 0, .addr = CODE, .size = 0x1000};

    auto [server_port, client_port] = kernel.CreatePortPair(1, "frd:u");
    ModuleCall call(kernel, memory, process);
    const std::array request{IPC::MakeHeader(0x0027, 1, 0), 0xC8A06402U};

    // Without a session there is nothing to send to, and the answer is empty at once
    REQUIRE_FALSE(call.Send(request));
    REQUIRE(call.Receive() == std::vector<u32>{});

    REQUIRE(call.Connect(*client_port));
    std::shared_ptr<Kernel::ServerSession> session;
    REQUIRE(server_port->Accept(&session).IsSuccess());
    REQUIRE(call.Send(request));
    REQUIRE_FALSE(call.Receive());

    // The server takes the request, which is in the command buffer of a thread that waits
    REQUIRE_FALSE(session->ShouldWait(nullptr));
    session->Acquire(nullptr);
    const auto thread = session->currently_handling;
    REQUIRE(thread->status == Kernel::ThreadStatus::WaitIPC);
    REQUIRE(thread->context.cpu_registers[15] == CODE + 0x40);
    std::array<u32, 2> arrived{};
    memory.ReadBlock(*process, thread->GetCommandBufferAddress(), arrived.data(), sizeof(arrived));
    REQUIRE(arrived == request);

    SECTION("with its answer") {
        const std::array answer{IPC::MakeHeader(0x0027, 2, 0), 0U, 222402U};
        memory.WriteBlock(*process, thread->GetCommandBufferAddress(), answer.data(),
                          sizeof(answer));
        session->currently_handling = nullptr;
        thread->ResumeFromWait();
        REQUIRE(call.Receive() == std::vector<u32>(answer.begin(), answer.end()));
    }
    SECTION("with memory another thread was given in between") {
        memory.ZeroBlock(*process, thread->GetCommandBufferAddress(), 0x100);
        session->currently_handling = nullptr;
        thread->ResumeFromWait();
        REQUIRE(call.Receive() == std::vector<u32>{});
    }
}
