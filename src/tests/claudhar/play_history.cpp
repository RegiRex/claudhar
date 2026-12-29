// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests of the emulated console's play history: what is noted as games start, pause and end, what
// a new session makes of a history that was cut off, and the ring once it is full.

#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "claudhar/play_history/play_history.h"
#include "common/file_util.h"

using namespace Claudhar::PlayHistory;

namespace {

constexpr u64 GAME = 0x0004000000123400;
constexpr u64 MENU = 0x0004003000008F02;

/// The events of a history from the oldest on, each as minute * 16 + event.
std::vector<u32> Events(const Log& log) {
    std::vector<u32> events;
    for (u32 i = 0; i < log.Length(); ++i) {
        events.push_back(log.Read((log.First() + i) % Log::CAPACITY, 1).at(0).info);
    }
    return events;
}

constexpr u32 At(u32 minute, u32 event) {
    return minute << 4 | event;
}

} // namespace

TEST_CASE("Play history notes a game and the pauses in it", "[core][play_history]") {
    Log log;
    log.Suspend(1); // Nothing runs
    log.Close(1);
    log.PowerOff(1);
    REQUIRE(log.Length() == 0);

    log.Start(GAME, false, 10);
    log.Suspend(12);
    log.Suspend(13);
    log.Resume(15);
    log.Resume(16);
    log.PowerOff(20);
    log.PowerOff(21);
    REQUIRE(Events(log) == std::vector<u32>{At(10, Launched), At(12, Suspended), At(15, Resumed),
                                            At(20, Closed), At(20, PoweredOff)});
    const auto first = log.Read(0, 100);
    REQUIRE(first.size() == 5);
    REQUIRE(first[0].title_high == 0x00040000);
    REQUIRE(first[0].title_low == 0x00123400);
    REQUIRE(first[4].title_high == 0xFFFFFFFF);
    REQUIRE(log.Read(5, 1).empty());

    // The menu goes on after the game that was open beside it
    log.Clear();
    log.Start(GAME, false, 30);
    log.Close(31);
    log.PowerOff(33);
    log.Start(MENU, true, 40);
    log.Suspend(41);            // It is no game
    log.Start(GAME, false, 42); // Without an end before it
    REQUIRE(Events(log) == std::vector<u32>{At(30, Launched), At(31, Closed), At(33, PoweredOff),
                                            At(40, MenuLaunched), At(42, PoweredOff),
                                            At(42, Launched)});
}

TEST_CASE("Play history outlives the app", "[core][play_history]") {
    const std::string path = "claudhar_test_play_history.dat";
    FileUtil::Delete(path);
    {
        Log log;
        log.Open(path);
        log.Start(GAME, false, 10);
        log.Alive(14); // And then the app was killed
    }
    {
        Log log;
        log.Open(path);
        REQUIRE(Events(log) == std::vector<u32>{At(10, Launched), At(14, PoweredOff)});
        log.Start(GAME, false, 20);
        log.PowerOff(21);
    }
    Log log;
    log.Open(path);
    REQUIRE(Events(log) == std::vector<u32>{At(10, Launched), At(14, PoweredOff), At(20, Launched),
                                            At(21, Closed), At(21, PoweredOff)});
    FileUtil::Delete(path);
}

TEST_CASE("Play history lets go of the oldest entries", "[core][play_history]") {
    Log log;
    for (u32 minute = 0; minute < Log::CAPACITY / 3 + 2; ++minute) {
        log.Start(GAME, false, minute); // Three entries each with the end of the last
    }
    REQUIRE(log.Length() == Log::CAPACITY);
    REQUIRE(log.First() == 3);
    REQUIRE(log.Read(3, 1).at(0).info == At(1, Launched));
    REQUIRE(log.Read(Log::CAPACITY - 1, 5).size() == 1);
}
