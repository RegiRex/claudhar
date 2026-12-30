// Copyright 2022-2024 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#version 450 core
#extension GL_ARB_separate_shader_objects : enable

layout (location = 0) in vec2 frag_tex_coord;
layout (location = 0) out vec4 color;

layout (push_constant, std140) uniform DrawInfo {
    mat4 modelview_matrix;
    vec4 screen_area;
    vec4 image_size;
    int screen_id_l;
    int screen_id_r;
    float output_rows;
    int reverse_interlaced;
    float edge_sharpness;
    float output_columns;
};

layout (set = 0, binding = 0) uniform sampler2D screen_textures[3];

// The screen can be a part of a larger image (the render target its picture was drawn into, of
// which it is shown without a copy): the samples keep to that part, as the edge of an image of
// the screen's own would keep them, and take nothing of what lies beside it
vec2 ScreenCoord() {
    if (screen_area.z > screen_area.x && screen_area.w > screen_area.y) {
        return clamp(frag_tex_coord, screen_area.xy + 0.5 * image_size.zw,
                     screen_area.zw - 0.5 * image_size.zw);
    }
    return frag_tex_coord;
}

vec4 GetScreen(int screen_id, vec2 coord) {
#ifdef ARRAY_DYNAMIC_INDEX
    return texture(screen_textures[screen_id], coord);
#else
    switch (screen_id) {
    case 0:
        return texture(screen_textures[0], coord);
    case 1:
        return texture(screen_textures[1], coord);
    case 2:
        return texture(screen_textures[2], coord);
    }
#endif
}

// Claudhar: what goes on above and below the HOME Menu's bottom screen on a higher display, drawn
// over the screen itself with the rows of the buttons at that edge. The texture coordinate goes
// beyond the edge by the distance. A button repeats its last row up to the display's edge, and what
// is on it moves half as far, so that it is in the middle of the taller button. The theme beside
// the buttons is blurred along the edge, the more the further away, so that it goes on without a
// seam. The places are those of the menu's 320x240 picture, seen to be the same in every theme.
// Whether the buttons are there is seen by their borders: a page without them is only blurred.
const vec2 CONSOLE = vec2(320.0, 240.0);
const float LEFT_END = 52.0;    // The upper left button with its border
const float RIGHT_BEGIN = 268.0; // The upper right one

// The colour at a column and row of the console's picture
vec4 At(vec2 place) {
    vec2 share = clamp(place / CONSOLE, 0.0, 1.0);
    int turned = reverse_interlaced - 2;
    share = vec2((turned & 2) != 0 ? 1.0 - share.x : share.x,
                 (turned & 1) != 0 ? 1.0 - share.y : share.y);
    // (The screens lie on their side: down the screen is along x here, and along it is y)
    vec2 coord = screen_area.xy + share.yx * (screen_area.zw - screen_area.xy);
    return GetScreen(screen_id_l, clamp(coord, screen_area.xy + 0.5 * image_size.zw,
                                        screen_area.zw - 0.5 * image_size.zw));
}

float Difference(vec4 a, vec4 b) {
    vec3 apart = abs(a.rgb - b.rgb);
    return max(apart.r, max(apart.g, apart.b));
}

// Whether an upper corner has its button: the same colour at two plain places of a row, and a
// light and a dark line at the button's side, in two of its rows
bool HasUpperButton(vec2 plain, float side) {
    for (float row = 7.5; row < 20.0; row += 10.0) {
        vec4 fill = At(vec2(plain.x, row));
        if (Difference(fill, At(vec2(plain.y, row))) > 0.1) {
            return false;
        }
        float line = 0.0;
        for (float column = -1.5; column < 2.0; column += 1.0) {
            line = max(line, Difference(At(vec2(side + column, row)),
                                        At(vec2(side + column + 1.0, row))));
        }
        if (line < 0.15) {
            return false;
        }
    }
    return true;
}

// Whether the lower bar is there: hardly a change of colour along the last row, but for the lines
// between buttons, and a line where the bar begins
bool HasLowerBar() {
    int changes = 0;
    vec4 last = At(vec2(10.0, 239.5));
    for (float column = 30.0; column < 320.0; column += 20.0) {
        vec4 next = At(vec2(column, 239.5));
        changes += Difference(last, next) > 0.06 ? 1 : 0;
        last = next;
    }
    if (changes > 3) {
        return false;
    }
    for (float column = 60.0; column < 300.0; column += 140.0) {
        float line = 0.0;
        for (float row = 212.5; row < 219.0; row += 1.0) {
            line = max(line, Difference(At(vec2(column, row)), At(vec2(column, row + 1.0))));
        }
        if (line < 0.06) {
            return false;
        }
    }
    return true;
}

// The theme beyond the edge, at `row` and blurred between two columns
vec4 Blurred(float column, float row, float beyond, vec2 columns) {
    const int TAPS = 16; // To each side
    vec4 sum = vec4(0.0);
    float weights = 0.0;
    for (int i = -TAPS; i <= TAPS; ++i) {
        float share = float(i) / float(TAPS);
        float weight = exp(-3.0 * share * share);
        sum += weight * At(vec2(clamp(column + share * beyond * 1.5, columns.x, columns.y), row));
        weights += weight;
    }
    return sum / weights;
}

// The row shown at `row` between the upper buttons. The icons there stand on the theme and move with
// the ones on the buttons, by `shift`, and the theme behind them with them: they and the frame of a
// selected one end above row 34. The theme from there to row 40, where the frame of a selected icon
// of the grid can begin, is drawn out to fill what they leave. Beside the buttons' lower corners it
// moves less, to join the theme below the buttons.
float MovedRow(float column, float row, float shift) {
    const float ICONS_END = 34.0;
    const float GRID_BEGIN = 40.0;
    float share = clamp((row + shift - ICONS_END) / (GRID_BEGIN - ICONS_END + shift), 0.0, 1.0);
    float moved = share > 0.0 ? mix(ICONS_END, GRID_BEGIN, share) : row + shift;
    float inwards = min(column - LEFT_END, RIGHT_BEGIN - column);
    float below = smoothstep(ICONS_END - shift, 31.0, row);
    return mix(row, moved, mix(1.0, smoothstep(0.0, 9.0, inwards), below));
}

vec4 BeyondEdge() {
    vec2 share = ((frag_tex_coord - screen_area.xy) / (screen_area.zw - screen_area.xy)).yx;
    int turned = reverse_interlaced - 2;
    float column = ((turned & 2) != 0 ? 1.0 - share.x : share.x) * CONSOLE.x;
    float row = ((turned & 1) != 0 ? 1.0 - share.y : share.y) * CONSOLE.y;
    // The console's rows from the picture's edge to the display's: output_rows is this part's
    // height on the display and output_columns the picture's width
    bool upper = row < CONSOLE.y / 2.0;
    float gap = output_rows * CONSOLE.x / output_columns - (upper ? 40.0 : 21.0);

    if (upper) {
        bool left = column < LEFT_END;
        bool right = column >= RIGHT_BEGIN;
        bool has_left = HasUpperButton(vec2(6.5, 46.5), 50.5);
        bool has_right = HasUpperButton(vec2(316.5, 298.0), 268.5);
        if ((left && has_left) || (right && has_right)) {
            // A plain row below what is on the button; towards its inner side above the round
            // corner there, by and by, as the button's colour changes from row to row
            float inwards = min(column, CONSOLE.x - column);
            float plain = mix(28.5, 23.5, clamp((inwards - 39.0) / 7.0, 0.0, 1.0));
            if (row >= plain) {
                discard;
            }
            return At(vec2(column, clamp(row + gap / 2.0, 0.5, plain)));
        }
        float source = has_left && has_right ? MovedRow(column, row, gap / 2.0) : row;
        if (source >= 0.0) {
            if (source == row) {
                discard;
            }
            return At(vec2(column, source));
        }
        return Blurred(column, 0.5, -source,
                       vec2(has_left ? LEFT_END + 1.5 : 0.0,
                            has_right ? RIGHT_BEGIN - 1.5 : CONSOLE.x));
    }
    if (HasLowerBar()) {
        // A plain row above the text; below the round corners at the bar's ends
        float plain = column < 11.0 || column > 309.0 ? 222.5 : 219.5;
        if (row <= plain) {
            discard;
        }
        return At(vec2(column, clamp(row - gap / 2.0, plain, 239.5)));
    }
    if (row <= CONSOLE.y) {
        discard;
    }
    return Blurred(column, 239.5, row - CONSOLE.y, vec2(0.0, CONSOLE.x));
}

void main() {
    // (PresentUniformData::BEYOND_EDGE)
    color = reverse_interlaced >= 2 ? BeyondEdge() : GetScreen(screen_id_l, ScreenCoord());
}
