// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests of how the HOME Menu's bottom screen is spread over a higher display.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include "claudhar/home_menu/bottom_spread.h"

using Catch::Approx;
using Claudhar::HomeMenu::BottomSpread;

TEST_CASE("HOME Menu bottom screen: only displays somewhat higher than 4:3", "[core][home_menu]") {
    REQUIRE(BottomSpread::Fits(1240, 1080));
    REQUIRE_FALSE(BottomSpread::Fits(640, 480));   // 4:3 itself
    REQUIRE_FALSE(BottomSpread::Fits(1920, 1080)); // Wider
    REQUIRE_FALSE(BottomSpread::Fits(1080, 1920)); // Upright
    REQUIRE_FALSE(BottomSpread::Fits(0, 1080));
}

TEST_CASE("HOME Menu bottom screen: parts join up and keep their shape", "[core][home_menu]") {
    const auto parts = BottomSpread::Parts(1240.f, 1080.f);
    REQUIRE(parts.front().top == 0.f);
    REQUIRE(parts.back().bottom == Approx(1.f));
    for (std::size_t i = 1; i < parts.size(); ++i) {
        REQUIRE(parts[i].top == Approx(parts[i - 1].bottom));
        REQUIRE(parts[i].source_top == Approx(parts[i - 1].source_bottom));
    }
    // 1240 / 320 pixels for each row of the console's, in the three parts with something in them
    for (const std::size_t i : {0, 2, 4}) {
        const auto& part = parts[i];
        const float rows = (part.source_bottom - part.source_top) * 240.f;
        REQUIRE((part.bottom - part.top) * 1080.f == Approx(rows * 1240.f / 320.f).epsilon(0.001));
    }
}

TEST_CASE("HOME Menu bottom screen: a touch finds what is shown there", "[core][home_menu]") {
    const auto source = [](float y) { return BottomSpread::SourceOf(y, 1240.f, 1080.f, false); };
    REQUIRE(source(0.f) == Approx(0.f));
    REQUIRE(source(0.5f) == Approx((30.f + 207.f) / 480.f).margin(0.02));
    REQUIRE(source(1.f) == Approx(1.f));
    for (const auto& part : BottomSpread::Parts(1240.f, 1080.f)) {
        REQUIRE(source((part.top + part.bottom) / 2.f) ==
                Approx((part.source_top + part.source_bottom) / 2.f));
    }
    // On a 4:3 display nothing moves
    REQUIRE(BottomSpread::SourceOf(0.3f, 640.f, 480.f, false) == Approx(0.3f));
}

TEST_CASE("HOME Menu bottom screen: whole, with its edges going on", "[core][home_menu]") {
    const auto parts = BottomSpread::WholeParts(1240.f, 1080.f);
    REQUIRE((parts[0].bottom - parts[0].top) * 1080.f == Approx(930.f));
    REQUIRE(parts[0].top * 1080.f == Approx(75.f));
    REQUIRE(parts[1].top == 0.f);
    REQUIRE(parts[2].bottom == 1.f);
    // As much beyond the edge in the picture's measure as on the display, and everywhere over the
    // same place of the picture itself
    REQUIRE(parts[1].source_top * 930.f == Approx(-75.f));
    REQUIRE((parts[2].source_bottom - 1.f) * 930.f == Approx(75.f));
    REQUIRE(parts[1].bottom * 1080.f == Approx(75.f + 930.f * 29.f / 240.f));
    REQUIRE(parts[2].top * 1080.f == Approx(75.f + 930.f * 220.f / 240.f));

    const auto source = [](float y) { return BottomSpread::SourceOf(y, 1240.f, 1080.f, true); };
    REQUIRE(source(0.f) == 0.f);
    REQUIRE(source(0.5f) == Approx(0.5f));
    REQUIRE(source(1.f) == 1.f);
    REQUIRE(source(parts[0].top + 0.1f) == Approx(0.1f * 1080.f / 930.f));
}
