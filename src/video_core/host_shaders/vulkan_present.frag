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

// Claudhar: the colour beside the HOME Menu's bottom screen on a higher display: that of the
// screen's edge, blurred along the edge the more the further away it is, so that the theme goes
// on without a seam. The texture coordinate lies beyond the edge by the distance. (The screens lie
// on their side: down the screen is along x here, 240 rows, and along it is y, 320 columns)
vec4 BeyondEdge(int screen_id) {
    const int TAPS = 16; // To each side
    vec2 edge = ScreenCoord();
    vec2 size = screen_area.zw - screen_area.xy;
    float rows = abs(frag_tex_coord.x - edge.x) / size.x * 240.0;
    float reach = rows * 1.5 / 320.0 * size.y;
    vec4 sum = vec4(0.0);
    float weights = 0.0;
    for (int i = -TAPS; i <= TAPS; ++i) {
        float place = float(i) / float(TAPS);
        float weight = exp(-3.0 * place * place);
        float along = clamp(edge.y + place * reach, screen_area.y + 0.5 * image_size.w,
                            screen_area.w - 0.5 * image_size.w);
        sum += weight * GetScreen(screen_id, vec2(edge.x, along));
        weights += weight;
    }
    return sum / weights;
}

void main() {
    // (PresentUniformData::EDGE_BLUR)
    color = reverse_interlaced == 2 ? BeyondEdge(screen_id_l)
                                    : GetScreen(screen_id_l, ScreenCoord());
}
