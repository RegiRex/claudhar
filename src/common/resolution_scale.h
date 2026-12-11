// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:". Taken from
// Azahar-rf (rfandango), see docs/AZAHAR_PORTS.md.

#pragma once

#include <algorithm>
#include <cmath>
#include <compare>
#include <concepts>
#include <fmt/format.h>
#include "common/common_types.h"

namespace Common {

/**
 * Host pixels per pixel of the console, in steps of a quarter. The console's images are made of
 * tiles of eight by eight pixels, so what is made of whole tiles takes up whole host pixels at
 * each of these scales.
 */
class ResolutionScale {
public:
    /// Steps of a whole factor
    static constexpr u32 STEPS = 4;

    /// The console's own resolution
    constexpr ResolutionScale() = default;

    [[nodiscard]] static constexpr ResolutionScale FromSteps(u32 steps) noexcept {
        ResolutionScale scale;
        scale.steps = steps;
        return scale;
    }

    [[nodiscard]] static constexpr ResolutionScale Whole(u32 factor) noexcept {
        return FromSteps(factor * STEPS);
    }

    /// The scale closest to a factor, the console's own resolution at the least
    [[nodiscard]] static ResolutionScale Closest(float factor) noexcept {
        return FromSteps(static_cast<u32>(
            std::max(std::lround(factor * static_cast<float>(STEPS)), static_cast<long>(STEPS))));
    }

    /// The smallest scale at which so many of the console's pixels take up so many host pixels,
    /// the console's own resolution at the least
    [[nodiscard]] static constexpr ResolutionScale Covering(u32 host_pixels, u32 pixels) noexcept {
        return FromSteps(std::max((host_pixels * STEPS + pixels - 1) / pixels, STEPS));
    }

    [[nodiscard]] constexpr u32 Steps() const noexcept {
        return steps;
    }

    [[nodiscard]] constexpr float Factor() const noexcept {
        return static_cast<float>(steps) / static_cast<float>(STEPS);
    }

    /// The whole factor that is the same or the next one above
    [[nodiscard]] constexpr u32 RoundedUp() const noexcept {
        return (steps + STEPS - 1) / STEPS;
    }

    [[nodiscard]] constexpr bool IsNative() const noexcept {
        return steps == STEPS;
    }

    constexpr auto operator<=>(const ResolutionScale&) const noexcept = default;

    // Claudhar: the scaling of lengths and positions, which Azahar-rf has in its SurfaceScale
    // (that also halves an axis, which Claudhar's surfaces do not do). At a whole factor each
    // of these is the multiplication or division it replaces. At the others a host pixel
    // belongs to the guest pixel its centre lies in, which is also what the host goes by
    // when it decides whether a triangle covers a pixel: guest rectangles that touch come
    // out as host rectangles that touch.

    /// The first host pixel of a guest pixel: the first one with its centre at or past the
    /// guest pixel's border.
    template <std::integral T>
    [[nodiscard]] constexpr T Host(T value) const noexcept {
        return (value * static_cast<T>(steps) * 4 + 7) >> 4;
    }

    /// Where the border of a guest pixel lies in host pixels, which may be inside one.
    template <std::integral T>
    [[nodiscard]] constexpr float Border(T value) const noexcept {
        return static_cast<float>(value * static_cast<T>(steps)) / static_cast<float>(STEPS);
    }

    /// The guest pixel a host pixel belongs to: the one its centre lies in.
    [[nodiscard]] constexpr u32 Guest(u32 value) const noexcept {
        return (value * 8 + 4) / (steps * 2);
    }

    /// The number of guest pixels, counted from the first, that so many host pixels belong
    /// to: one past the guest pixel of the last of them.
    [[nodiscard]] constexpr u32 GuestEnd(u32 value) const noexcept {
        return value == 0 ? 0 : Guest(value - 1) + 1;
    }

    /// A guest rectangle in host pixels. For any type with left, top, right and bottom.
    template <typename Rect>
    [[nodiscard]] constexpr Rect HostRect(const Rect& rect) const noexcept {
        return Rect{Host(rect.left), Host(rect.top), Host(rect.right), Host(rect.bottom)};
    }

    /// The guest pixels that the host pixels of a rectangle belong to, whichever of top and
    /// bottom is the larger.
    template <typename Rect>
    [[nodiscard]] constexpr Rect GuestRect(const Rect& rect) const noexcept {
        const bool y_up = rect.top >= rect.bottom;
        return Rect{Guest(rect.left), y_up ? GuestEnd(rect.top) : Guest(rect.top),
                    GuestEnd(rect.right), y_up ? Guest(rect.bottom) : GuestEnd(rect.bottom)};
    }

private:
    u32 steps = STEPS;
};

} // namespace Common

template <>
struct fmt::formatter<Common::ResolutionScale> : fmt::formatter<float> {
    auto format(const Common::ResolutionScale& scale, fmt::format_context& ctx) const {
        return fmt::formatter<float>::format(scale.Factor(), ctx);
    }
};
