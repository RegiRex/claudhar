// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:". Taken from
// Azahar-rf's tests of its SurfaceScale (rfandango), see docs/AZAHAR_PORTS.md.

// Claudhar: tests of Common::ResolutionScale, the internal resolution in steps of a quarter.
// They hold it to two things. At a whole factor every operation is the multiplication or
// division Azahar did before, so nothing changes for the factors that existed. At the other
// factors each guest pixel gets host pixels of its own, a host pixel belongs to the guest
// pixel its centre lies in, and what is made of whole tiles takes up whole host pixels.

#include <catch2/catch_test_macros.hpp>
#include "common/math_util.h"
#include "common/resolution_scale.h"

using Common::ResolutionScale;

namespace {

constexpr u32 LOWEST = ResolutionScale::STEPS;
constexpr u32 HIGHEST = 18 * ResolutionScale::STEPS;

/// Calls `func` with each scale a surface can have. Test thread only.
void ForEachScale(auto&& func) {
    for (u32 steps = LOWEST; steps <= HIGHEST; steps++) {
        func(ResolutionScale::FromSteps(steps));
    }
}

} // Anonymous namespace

TEST_CASE("ResolutionScale::Host (a host pixel belongs to the guest pixel its centre is in)",
          "[claudhar][resolution_scale]") {
    ForEachScale([](const ResolutionScale& scale) {
        const double factor = scale.Factor();
        REQUIRE(scale.Host(0u) == 0);
        for (u32 pixel = 0; pixel < 1024; pixel++) {
            const u32 first = scale.Host(pixel);
            const u32 end = scale.Host(pixel + 1);
            // Every guest pixel has host pixels of its own
            REQUIRE(first < end);
            REQUIRE(first + 0.5 >= pixel * factor);
            REQUIRE(first - 0.5 < pixel * factor);
            REQUIRE(scale.Border(pixel) == static_cast<float>(pixel * factor));
            REQUIRE(scale.GuestEnd(end) == pixel + 1);
            for (u32 host = first; host < end; host++) {
                REQUIRE(scale.Guest(host) == pixel);
            }
            const Common::Rectangle<u32> host_rect{first, 1, end, 0};
            REQUIRE(scale.GuestRect(host_rect).left == pixel);
            REQUIRE(scale.GuestRect(host_rect).right == pixel + 1);
        }
    });
}

TEST_CASE("ResolutionScale::Host (whole tiles take up whole host pixels)",
          "[claudhar][resolution_scale]") {
    ForEachScale([](const ResolutionScale& scale) {
        const u32 tile = scale.Host(8u);
        REQUIRE(tile == scale.Steps() * 2);
        for (u32 pixel = 0; pixel < 1024; pixel++) {
            for (const u32 tiles : {1, 3, 30, 64}) {
                REQUIRE(scale.Host(pixel + 8 * tiles) == scale.Host(pixel) + tile * tiles);
            }
        }
    });
}

TEST_CASE("ResolutionScale::Host (before the first pixel)", "[claudhar][resolution_scale]") {
    ForEachScale([](const ResolutionScale& scale) {
        const s32 tile = scale.Host(8);
        for (s32 pixel = -1024; pixel < 0; pixel++) {
            REQUIRE(scale.Host(pixel) == scale.Host(pixel + 1024) - 128 * tile);
        }
    });
}

TEST_CASE("ResolutionScale (whole factors are the products and quotients they replace)",
          "[claudhar][resolution_scale]") {
    for (u32 factor = 1; factor <= 18; factor++) {
        const ResolutionScale scale = ResolutionScale::Whole(factor);
        for (u32 pixel = 0; pixel < 1024; pixel++) {
            REQUIRE(scale.Host(pixel) == pixel * factor);
            REQUIRE(scale.Host(-static_cast<s32>(pixel)) == -static_cast<s32>(pixel * factor));
            REQUIRE(scale.Border(pixel) == static_cast<float>(pixel * factor));
            REQUIRE(scale.GuestEnd(pixel * factor) == pixel);
            REQUIRE(scale.Guest(pixel) == pixel / factor);
            REQUIRE(scale.GuestEnd(pixel) == (pixel + factor - 1) / factor);
        }
        // A rectangle as the cache has them, with the top above the bottom, and back.
        const Common::Rectangle<u32> guest{24, 240, 400, 16};
        const Common::Rectangle<u32> host = scale.HostRect(guest);
        REQUIRE(host == guest * factor);
        REQUIRE(scale.GuestRect(host) == guest);
        REQUIRE(scale.GuestRect(host) == host / factor);
    }
}

TEST_CASE("ResolutionScale (the screens at 4.5 times)", "[claudhar][resolution_scale]") {
    const ResolutionScale scale = ResolutionScale::Closest(4.5f);
    REQUIRE(scale.Host(400u) == 1800);
    REQUIRE(scale.Host(240u) == 1080);
    REQUIRE(scale.Host(320u) == 1440);
    REQUIRE(scale.GuestEnd(1080) == 240);
    REQUIRE(scale.RoundedUp() == 5);
    REQUIRE_FALSE(scale.IsNative());
    REQUIRE(scale > ResolutionScale::Whole(4));
    REQUIRE(scale < ResolutionScale::Whole(5));
}

TEST_CASE("ResolutionScale::Closest", "[claudhar][resolution_scale]") {
    REQUIRE(ResolutionScale::Closest(5.f) == ResolutionScale::Whole(5));
    REQUIRE(ResolutionScale::Closest(4.6f).Factor() == 4.5f);
    REQUIRE(ResolutionScale::Closest(4.5f).RoundedUp() == 5);
    REQUIRE(ResolutionScale::Closest(5.f).RoundedUp() == 5);
    REQUIRE(ResolutionScale::Closest(0.3f).IsNative());
    REQUIRE(ResolutionScale{}.IsNative());
    REQUIRE(fmt::format("{} {}", ResolutionScale::Closest(4.75f), ResolutionScale::Whole(5)) ==
            "4.75 5");
}
