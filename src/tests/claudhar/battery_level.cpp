// Copyright 2027 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The battery level told to 3DS programs: each step on both of its sides, and the ends.

#include <catch2/catch_test_macros.hpp>
#include "claudhar/battery/battery_level.h"

using Claudhar::Battery::LevelForPercent;

TEST_CASE("Battery level changes at the owner's steps", "[core][battery]") {
    REQUIRE(LevelForPercent(100) == 5);
    REQUIRE(LevelForPercent(86) == 5);
    REQUIRE(LevelForPercent(85) == 4);
    REQUIRE(LevelForPercent(50) == 4);
    REQUIRE(LevelForPercent(49) == 3);
    REQUIRE(LevelForPercent(15) == 3);
    REQUIRE(LevelForPercent(14) == 2);
    REQUIRE(LevelForPercent(6) == 2);
    REQUIRE(LevelForPercent(5) == 1);
    REQUIRE(LevelForPercent(0) == 1);
}
