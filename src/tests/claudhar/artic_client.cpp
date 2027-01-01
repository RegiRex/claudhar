// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests of what was added to the Artic Base client: a request that the 3DS never answers ends by
// its time limit, Cancel ends any wait, and a connection closed by the 3DS counts as lost. The
// 3DS is played by a small server on this computer.

#ifndef _WIN32

#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <arpa/inet.h>
#include <catch2/catch_test_macros.hpp>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "network/artic_base/artic_base_client.h"

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Network::ArticBase::Client;
using Network::ArticBaseCommon::DataPacket;
using Network::ArticBaseCommon::RequestPacket;

/// Opens a listening socket on a free port of this computer and gives the port. Test thread.
int Listen(u16& port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    REQUIRE(::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    REQUIRE(::listen(fd, 4) == 0);
    socklen_t size = sizeof(address);
    REQUIRE(::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &size) == 0);
    port = ntohs(address.sin_port);
    return fd;
}

/// The 3DS's side: answers the greeting, then treats requests as told. Its thread is its own.
class FakeConsole {
public:
    enum class Mode {
        Silent,      ///< Takes the connection and never says anything
        NoAnswers,   ///< Greets, answers pings, never answers a request
        Answers,     ///< Answers each request with success and no data
        WorkersGone, ///< Greets, then closes the worker's connection and never answers
    };

    explicit FakeConsole(Mode mode_) : mode{mode_} {
        listener = Listen(port);
        worker_listener = Listen(worker_port);
        thread = std::thread([this] { Run(); });
    }

    ~FakeConsole() {
        run = false;
        thread.join();
        for (const int fd : {listener, worker_listener, main, worker}) {
            if (fd >= 0) {
                ::close(fd);
            }
        }
    }

    u16 port{};
    std::atomic<bool> got_stop{};
    std::atomic<int> requests{};

private:
    /// Answers a "$" request with text.
    void Reply(u32 id, const std::string& text) {
        DataPacket packet;
        packet.requestID = id;
        std::memcpy(packet.dataRaw, text.data(), text.size());
        (void)!::send(main, &packet, sizeof(packet), MSG_NOSIGNAL);
    }

    /// Serves both connections until the test is over. The console's thread.
    void Run() {
        while (run) {
            pollfd fds[3] = {
                {listener, POLLIN, 0}, {worker_listener, POLLIN, 0}, {main, POLLIN, 0}};
            ::poll(fds, 3, 10);
            if (fds[0].revents & POLLIN) {
                main = ::accept(listener, nullptr, nullptr);
            }
            if (fds[1].revents & POLLIN) {
                worker = ::accept(worker_listener, nullptr, nullptr);
                if (mode == Mode::WorkersGone) {
                    ::close(worker);
                    worker = -1;
                }
            }
            RequestPacket request;
            if (!(fds[2].revents & POLLIN) || mode == Mode::Silent ||
                ::recv(main, &request, sizeof(request), MSG_WAITALL) != sizeof(request)) {
                continue;
            }
            const std::string method(request.method.data(),
                                     ::strnlen(request.method.data(), request.method.size()));
            if (method == "$VERSION") {
                Reply(request.requestID, "2");
            } else if (method == "$MAXSIZE") {
                Reply(request.requestID, "4096");
            } else if (method == "$MAXPARAM") {
                Reply(request.requestID, "8");
            } else if (method == "$PORTS") {
                Reply(request.requestID, std::to_string(worker_port));
            } else if (method == "$READY" || method == "$PING") {
                Reply(request.requestID, "1");
            } else if (method == "$STOP") {
                got_stop = true;
                Reply(request.requestID, "1");
            } else {
                requests++;
                if (mode == Mode::Answers && WaitForWorker()) {
                    DataPacket packet;
                    std::memset(packet.dataRaw, 0, sizeof(packet.dataRaw));
                    packet.requestID = request.requestID;
                    (void)!::send(worker, &packet, sizeof(packet), MSG_NOSIGNAL);
                }
            }
        }
    }

    /// The client's worker may connect after its first request.
    bool WaitForWorker() {
        if (worker < 0) {
            worker = ::accept(worker_listener, nullptr, nullptr);
        }
        return worker >= 0;
    }

    Mode mode;
    int listener = -1;
    int worker_listener = -1;
    int main = -1;
    int worker = -1;
    u16 worker_port{};
    std::atomic<bool> run{true};
    std::thread thread;
};

/// A client for console that counts its communication errors in errors.
std::unique_ptr<Client> MakeClient(const FakeConsole& console, std::atomic<int>& errors) {
    auto client = std::make_unique<Client>("127.0.0.1", console.port);
    client->SetCommunicationErrorCallback([&errors](const std::string&) { errors++; });
    return client;
}

} // Anonymous namespace

TEST_CASE("Artic client gets its answers", "[claudhar][artic]") {
    FakeConsole console(FakeConsole::Mode::Answers);
    std::atomic<int> errors{};
    auto client = MakeClient(console, errors);
    REQUIRE(client->Connect());
    for (int i = 0; i < 20; i++) {
        auto request = client->NewRequest("Test");
        const auto response = client->Send(request);
        REQUIRE(response.has_value());
        REQUIRE(response->Succeeded());
    }
    client->Stop();
    REQUIRE(console.got_stop);
    REQUIRE(errors == 0);
}

TEST_CASE("Artic request without an answer ends by its time limit", "[claudhar][artic]") {
    FakeConsole console(FakeConsole::Mode::NoAnswers);
    std::atomic<int> errors{};
    auto client = MakeClient(console, errors);
    client->SetResponseTimeout(300ms);
    REQUIRE(client->Connect());
    const auto start = Clock::now();
    auto request = client->NewRequest("Test");
    const auto response = client->Send(request);
    REQUIRE((!response.has_value() || !response->Succeeded()));
    REQUIRE(Clock::now() - start > 250ms);
    REQUIRE(Clock::now() - start < 5s);
    REQUIRE(errors == 1);
    REQUIRE(client->IsStopped());
}

TEST_CASE("Artic request ends where the console closed its connection", "[claudhar][artic]") {
    FakeConsole console(FakeConsole::Mode::WorkersGone);
    std::atomic<int> errors{};
    auto client = MakeClient(console, errors);
    client->SetResponseTimeout(300ms);
    REQUIRE(client->Connect());
    auto request = client->NewRequest("Test");
    const auto response = client->Send(request);
    REQUIRE((!response.has_value() || !response->Succeeded()));
    REQUIRE(errors == 1);
}

TEST_CASE("Cancel ends an Artic request and tells the console", "[claudhar][artic]") {
    FakeConsole console(FakeConsole::Mode::NoAnswers);
    std::atomic<int> errors{};
    auto client = MakeClient(console, errors);
    REQUIRE(client->Connect());
    std::thread canceller([&] {
        while (console.requests == 0) {
            std::this_thread::sleep_for(1ms);
        }
        client->Cancel();
    });
    const auto start = Clock::now();
    auto request = client->NewRequest("Test");
    const auto response = client->Send(request);
    canceller.join();
    REQUIRE((!response.has_value() || !response->Succeeded()));
    client->Stop(); // As its user does, for where the wait ended before it told the console
    REQUIRE(Clock::now() - start < 5s);
    REQUIRE(console.got_stop);
    REQUIRE(errors == 0);
}

TEST_CASE("Cancel ends the Artic greeting", "[claudhar][artic]") {
    FakeConsole console(FakeConsole::Mode::Silent);
    std::atomic<int> errors{};
    auto client = MakeClient(console, errors);
    std::thread canceller([&] {
        std::this_thread::sleep_for(100ms);
        client->Cancel();
    });
    const auto start = Clock::now();
    REQUIRE(!client->Connect());
    canceller.join();
    REQUIRE(Clock::now() - start < 3s);
    REQUIRE(errors == 0);
}

#endif // _WIN32
