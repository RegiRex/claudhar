// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests of how the address space is shared out among the recompilers: nobody is given tables that
// might not fit later, applications come first, and room comes back when a program ends.

#include <algorithm>
#include <vector>
#include <catch2/catch_test_macros.hpp>

#include "claudhar/recompiler_room/recompiler_room.h"

namespace {

using Claudhar::ProgramKind;
using Claudhar::RecompilerRoom;
using T = RecompilerRoom::Thresholds;

/// How many tables fit into the made-up address space
std::size_t free_tables = 0;

/// Stands in for the look at the real address space. Test thread.
std::size_t CountFree(std::size_t most) {
    return std::min(most, free_tables);
}

} // Anonymous namespace

TEST_CASE("RecompilerRoom gives no tables that may not fit later", "[claudhar]") {
    RecompilerRoom room{&CountFree};
    for (std::size_t start = 0; start <= 32; start++) {
        free_tables = start;
        std::vector<RecompilerRoom::Share> shares;
        while (auto share = room.Ask(ProgramKind::Application)) {
            shares.push_back(std::move(share));
            free_tables--; // Its first table
        }
        // Every one of them can still make all its others, and the rest stays free
        if (!shares.empty()) {
            REQUIRE(free_tables >= shares.size() * (T::TABLES_EACH - 1) + T::KEPT_FREE);
        } else {
            REQUIRE(start < T::TABLES_EACH + T::KEPT_FREE);
        }
    }
    REQUIRE(room.Holders() == 0);
}

TEST_CASE("RecompilerRoom puts applications first", "[claudhar]") {
    RecompilerRoom room{&CountFree};
    free_tables = 32;
    REQUIRE_FALSE(room.Ask(ProgramKind::Module));
    REQUIRE(room.Ask(ProgramKind::System));
    free_tables = T::TABLES_EACH + T::KEPT_FREE;
    REQUIRE_FALSE(room.Ask(ProgramKind::System));
    REQUIRE(room.Ask(ProgramKind::Application));
}

TEST_CASE("RecompilerRoom takes room back", "[claudhar]") {
    RecompilerRoom room{&CountFree};
    free_tables = T::TABLES_EACH + T::KEPT_FREE;
    // Programs that open and close one after the other never use it up
    for (int i = 0; i < 100; i++) {
        auto share = room.Ask(ProgramKind::Application);
        REQUIRE(share);
        REQUIRE_FALSE(room.Ask(ProgramKind::Application));
        auto moved = std::move(share);
        REQUIRE_FALSE(share);
        REQUIRE(room.Holders() == 1);
    }
    REQUIRE(room.Holders() == 0);
}

TEST_CASE("RecompilerRoom leaves nothing reserved after looking", "[claudhar]") {
    // The real address space: asked far more often than it could hold if anything stayed
    for (int i = 0; i < 10000; i++) {
        REQUIRE(RecompilerRoom::Instance().Ask(ProgramKind::Application));
    }
}
