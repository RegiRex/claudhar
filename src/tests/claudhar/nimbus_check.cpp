// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Whether the console is taken for switched to Pretendo: the states seen on a console or read in
// Nimbus's code, and those in which its switch can stop. The texts hold no real account.

#include <catch2/catch_test_macros.hpp>
#include "claudhar/home_menu/nimbus_check.h"

using namespace Claudhar::HomeMenu;

namespace {

/// A console on which the switch went through.
NimbusFiles Finished() {
    return {
        .friends_account = 2,
        .friends_server = 1,
        .default_account = "AccountManager_20120607\nPersistentId=80000002\nFpLocalAccountId=2\n"
                           "IsCommitted=1\nAccountId=\n",
        .rules = "nintendowifi\\.net\npretendo.cc\nnintendo\\.net\npretendo.cc\n"
                 "pokemon-gl\\.com\npretendo.cc\n",
    };
}

} // Anonymous namespace

TEST_CASE("Nimbus's finished switch is told from the others", "[core][home_menu]") {
    NimbusFiles files = Finished();
    REQUIRE(JudgeNimbus(files) == NimbusState::Finished);

    SECTION("never run, or without any accounts") {
        REQUIRE(JudgeNimbus({}) == NimbusState::NotSwitched);
        REQUIRE(JudgeNimbus({.friends_account = 1}) == NimbusState::NotSwitched);
    }
    SECTION("back on Nintendo, with Pretendo's accounts still there") {
        files.friends_account = 1;
        files.rules.clear();
        REQUIRE(JudgeNimbus(files) == NimbusState::NotSwitched);
    }
    SECTION("no network account made for Pretendo") {
        files.default_account = "FpLocalAccountId=1\nIsCommitted=1\n";
        REQUIRE(JudgeNimbus(files) == NimbusState::HalfDone);
    }
    SECTION("the network account not committed, or not there") {
        files.default_account = "FpLocalAccountId=2\nIsCommitted=0\n";
        REQUIRE(JudgeNimbus(files) == NimbusState::HalfDone);
        files.default_account.clear();
        REQUIRE(JudgeNimbus(files) == NimbusState::HalfDone);
    }
    SECTION("the friends account on Nintendo's server") {
        files.friends_server = 0;
        REQUIRE(JudgeNimbus(files) == NimbusState::HalfDone);
    }
    SECTION("addresses missing, cut off or leading elsewhere") {
        files.rules = "nintendowifi\\.net\npretendo.cc\n";
        REQUIRE(JudgeNimbus(files) == NimbusState::HalfDone);
        files.rules = "nintendowifi\\.net\npretendo.cc\nnintendo\\.net";
        REQUIRE(JudgeNimbus(files) == NimbusState::HalfDone);
        files.rules = "nintendowifi\\.net\nexample.com\nnintendo\\.net\nexample.com\n";
        REQUIRE(JudgeNimbus(files) == NimbusState::HalfDone);
    }
    SECTION("addresses in another order, beside others") {
        files.rules = "other\\.com\nexample.com\r\nnintendo\\.net\r\npretendo.cc\r\n"
                      "nintendowifi\\.net\npretendo.cc";
        REQUIRE(JudgeNimbus(files) == NimbusState::Finished);
    }
}

TEST_CASE("Values of the network account module's text", "[core][home_menu]") {
    REQUIRE(FindValue("Head\nAB=1\nA=2\nB=\n", "A") == "2");
    REQUIRE(FindValue("A=2", "A") == "2");
    REQUIRE(FindValue("A=2\nB=\n", "B").empty());
    REQUIRE(FindValue("A\n", "A").empty());
    REQUIRE(FindValue("", "A").empty());
}
