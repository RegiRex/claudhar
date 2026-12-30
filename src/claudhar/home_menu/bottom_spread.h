// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The HOME Menu's bottom screen on a display that is higher than 4:3, as the AYN Thor's of
// 1240x1080: the menu's upper bar goes to the display's upper edge and its lower one to the lower
// edge, the icons stay in the middle, and nothing is stretched but the rows of plain background
// between them. If the theme is to keep its shape, the picture stays whole in the middle instead,
// and its edges go on above and below it: blurred, but for the buttons there, which are made taller
// with what is on them in their middle. The display draws the picture in these
// parts, and a touch goes back through the same parts to the place in the menu's own picture. Pure;
// for the thread that composes the screens and the one that brings touches.

#pragma once

#include <algorithm>
#include <array>
#include "common/common_types.h"

namespace Claudhar::HomeMenu {

/// A part of the picture: rows of the console's picture and where they are shown, both as shares
/// of the whole height.
struct SpreadPart {
    float source_top;
    float source_bottom;
    float top;
    float bottom;
};

struct BottomSpread {
    /// The rows of the console's 240 between which the menu's middle lies: below its upper bar
    /// and above its lower one, where its background shows.
    static constexpr float UPPER_ROW = 30.f;
    static constexpr float LOWER_ROW = 207.f;
    static constexpr float ROWS = 240.f;
    static constexpr float COLUMNS = 320.f;

    /// Whether a display of this size has rows left over with the picture at its full width. Not
    /// for much more than the Thor's shape, where the bars would be far from the icons.
    static constexpr bool Fits(u32 width, u32 height) {
        const float rows = static_cast<float>(height) * COLUMNS / static_cast<float>(width);
        return width != 0 && rows > ROWS + 1.f && rows <= ROWS * 1.25f;
    }

    /// The parts of a picture shown `width` by `height`, from the top down: the upper bar,
    /// background, the middle, background and the lower bar.
    static constexpr std::array<SpreadPart, 5> Parts(float width, float height) {
        const float scale = width / (COLUMNS * height); // A console row, as a share of the height
        const float gap = std::max(0.f, (1.f - ROWS * scale) / 2.f);
        const float upper = UPPER_ROW / ROWS;
        const float lower = LOWER_ROW / ROWS;
        const float middle_top = UPPER_ROW * scale + gap;
        const float middle_bottom = LOWER_ROW * scale + gap;
        return {{
            {0.f, upper, 0.f, UPPER_ROW * scale},
            {upper, upper, UPPER_ROW * scale, middle_top},
            {upper, lower, middle_top, middle_bottom},
            {lower, lower, middle_bottom, middle_bottom + gap},
            {lower, 1.f, middle_bottom + gap, 1.f},
        }};
    }

    /// The rows at the upper and the lower edge in which vulkan_present.frag moves what is on the
    /// menu's buttons: above, down to where a selected icon's frame can begin; below, from where
    /// the bar has its full colour. The shader has the same numbers.
    static constexpr float UPPER_BUTTON_ROWS = 40.f;
    static constexpr float LOWER_BUTTON_ROWS = 21.f;

    /// The parts of a picture that stays whole, in the order to draw them: itself, and over it
    /// what goes on above and below, each with the rows of the buttons at that edge. The source
    /// of those two begins beyond the picture's edge, for the shader to see how far it is.
    static constexpr std::array<SpreadPart, 3> WholeParts(float width, float height) {
        const float shown = ROWS * width / (COLUMNS * height);
        const float gap = std::max(0.f, (1.f - shown) / 2.f);
        const float beyond = gap / shown;
        const float upper = UPPER_BUTTON_ROWS / ROWS;
        const float lower = 1.f - LOWER_BUTTON_ROWS / ROWS;
        return {{
            {0.f, 1.f, gap, gap + shown},
            {-beyond, upper, 0.f, gap + upper * shown},
            {lower, 1.f + beyond, gap + lower * shown, 1.f},
        }};
    }

    /// The place in the console's picture, as a share of its height, of a place `y` in the one
    /// shown, which is whole or in parts. A place beside the whole picture counts as its edge.
    static constexpr float SourceOf(float y, float width, float height, bool whole) {
        if (whole) {
            const SpreadPart picture = WholeParts(width, height)[0];
            return std::clamp((y - picture.top) / (picture.bottom - picture.top), 0.f, 1.f);
        }
        const auto parts = Parts(width, height);
        for (const SpreadPart& part : parts) {
            if (y < part.bottom || &part == &parts.back()) {
                const float size = part.bottom - part.top;
                const float share = size > 0.f ? std::clamp((y - part.top) / size, 0.f, 1.f) : 0.f;
                return part.source_top + share * (part.source_bottom - part.source_top);
            }
        }
        return y;
    }
};

} // namespace Claudhar::HomeMenu
