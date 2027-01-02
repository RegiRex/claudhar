// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// See module_call.h.

#include <cstring>
#include "claudhar/friends_sign_in/module_call.h"
#include "common/logging/log.h"
#include "core/hle/ipc.h"
#include "core/hle/kernel/client_port.h"
#include "core/hle/kernel/client_session.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/process.h"
#include "core/hle/kernel/resource_limit.h"
#include "core/hle/kernel/thread.h"
#include "core/memory.h"

namespace Claudhar::FriendsSignIn {

std::optional<u32> FindExitThread(std::span<const u8> code) {
    constexpr u32 SVC_EXIT_THREAD = 0xEF000009;
    for (std::size_t at = 0; at + sizeof(u32) <= code.size(); at += sizeof(u32)) {
        u32 instruction;
        std::memcpy(&instruction, code.data() + at, sizeof(u32));
        if (instruction == SVC_EXIT_THREAD) {
            return static_cast<u32>(at);
        }
    }
    return std::nullopt;
}

ModuleCall::ModuleCall(Kernel::KernelSystem& kernel_, Memory::MemorySystem& memory_,
                       std::shared_ptr<Kernel::Process> process_)
    : kernel(kernel_), memory(memory_), process(std::move(process_)) {
    const auto& segment = process->codeset->CodeSegment();
    std::vector<u8> code(segment.size);
    memory.ReadBlock(*process, segment.addr, code.data(), code.size());
    if (const auto offset = FindExitThread(code)) {
        exit_address = segment.addr + *offset;
    } else {
        LOG_ERROR(Frontend, "Claudhar: no end of a thread in {}", process->codeset->GetName());
    }
}

// (A thread still without an answer is left waiting, which it does without an end)
ModuleCall::~ModuleCall() = default;

bool ModuleCall::Connect(Kernel::ClientPort& port) {
    session.reset();
    return port.Connect(&session).IsSuccess();
}

bool ModuleCall::Send(std::span<const u32> words) {
    constexpr u32 PRIORITY = 0x30; // As common for threads that are in no hurry
    if (!session || !exit_address ||
        !process->resource_limit->Reserve(Kernel::ResourceLimitType::Thread, 1)) {
        return false;
    }
    auto created = kernel.CreateThread("Claudhar request", *exit_address, PRIORITY, 0,
                                       process->ideal_processor, 0, process, false);
    if (created.Failed()) {
        process->resource_limit->Release(Kernel::ResourceLimitType::Thread, 1);
        return false;
    }
    thread = std::move(created).Unwrap();
    command = IPC::Header{words[0]}.command_id;
    memory.WriteBlock(*process, thread->GetCommandBufferAddress(), words.data(),
                      words.size_bytes());
    // The state of a thread that is in the system call; the session puts it to sleep
    thread->status = Kernel::ThreadStatus::Running;
    if (session->SendSyncRequest(thread).IsError()) {
        // (Only if the module has gone. The thread has nothing to wait for and ends)
        thread->status = Kernel::ThreadStatus::WaitIPC;
        thread->ResumeFromWait();
        return false;
    }
    return true;
}

std::optional<std::vector<u32>> ModuleCall::Receive() {
    if (!thread) {
        return std::vector<u32>{};
    }
    if (thread->status == Kernel::ThreadStatus::WaitIPC) {
        return std::nullopt;
    }
    // The answer stays in the thread's own memory, also after its end. Another thread of the
    // module could be given that memory in between, which clears it: hence the look at the header.
    std::vector<u32> words(1);
    const VAddr address = thread->GetCommandBufferAddress();
    memory.ReadBlock(*process, address, words.data(), sizeof(u32));
    thread.reset();
    const IPC::Header header{words[0]};
    const u32 size = 1 + header.normal_params_size + header.translate_params_size;
    if (header.command_id != command || size > IPC::COMMAND_BUFFER_LENGTH) {
        return std::vector<u32>{};
    }
    words.resize(size);
    memory.ReadBlock(*process, address, words.data(), size * sizeof(u32));
    return words;
}

} // namespace Claudhar::FriendsSignIn
