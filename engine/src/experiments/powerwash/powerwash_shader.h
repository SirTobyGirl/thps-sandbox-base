// Strict GLSL ES 3.00 shaders for THPS-Powerwash:
// 1) kGrimeVert / kGrimeFrag: thick wet brown-and-grey liquid dirt coating over level geometry,
//    dissolving organically to reveal the clean level textures underneath as `a_dirt` drops toward 0.
// 2) kSprayVert / kSprayFrag: pressurized foaming water jet droplets spraying from the board.
// No desktop-only GLSL: #version 300 es only, no gl_ClipDistance, no dual-source blending, no extensions.
#pragma once

namespace thps::experiments::powerwash {

inline constexpr const char* kGrimeVert = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform mat4 u_mvp;

layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in float a_dirt;

out vec3 v_world_pos;
out vec3 v_normal;
out float v_dirt;

void main() {
    v_world_pos = a_pos;
    v_normal = a_normal;
    v_dirt = a_dirt;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

inline constexpr const char* kGrimeFrag = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform vec3 u_cam_pos;

in vec3 v_world_pos;
in vec3 v_normal;
in float v_dirt;

out vec4 o_color;

float pw_hash3(vec3 p) {
    vec3 q = fract(p * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yxz + 33.33);
    return fract((q.x + q.y) * q.z);
}

float pw_noise3(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    vec3 u = f * f * (3.0 - 2.0 * f);

    float n000 = pw_hash3(i + vec3(0.0, 0.0, 0.0));
    float n100 = pw_hash3(i + vec3(1.0, 0.0, 0.0));
    float n010 = pw_hash3(i + vec3(0.0, 1.0, 0.0));
    float n110 = pw_hash3(i + vec3(1.0, 1.0, 0.0));
    float n001 = pw_hash3(i + vec3(0.0, 0.0, 1.0));
    float n101 = pw_hash3(i + vec3(1.0, 0.0, 1.0));
    float n011 = pw_hash3(i + vec3(0.0, 1.0, 1.0));
    float n111 = pw_hash3(i + vec3(1.0, 1.0, 1.0));

    float nx00 = mix(n000, n100, u.x);
    float nx10 = mix(n010, n110, u.x);
    float nx01 = mix(n001, n101, u.x);
    float nx11 = mix(n011, n111, u.x);
    float nxy0 = mix(nx00, nx10, u.y);
    float nxy1 = mix(nx01, nx11, u.y);
    return mix(nxy0, nxy1, u.z);
}

void main() {
    if (v_dirt <= 0.01) discard;

    vec3 N = normalize(v_normal);
    // Stretch vertically on walls for wet liquid drip streaks; keep isotropic puddles on floors/ramps.
    float wall_factor = clamp(1.0 - abs(N.y), 0.0, 1.0);
    vec3 sample_p = v_world_pos * vec3(0.024, mix(0.024, 0.009, wall_factor), 0.024);

    float n_coarse = pw_noise3(sample_p);
    float n_detail = pw_noise3(sample_p * 2.7 + vec3(n_coarse * 1.4, -n_coarse * 0.9, n_coarse * 1.1));
    float swirl = 0.62 * n_coarse + 0.38 * n_detail;

    // Organic wash boundary: dirt dissolves in ragged liquid patches rather than a flat triangle fade.
    float mask = v_dirt + (n_detail - 0.5) * 0.34;
    float cov = smoothstep(0.14, 0.44, mask);
    if (cov < 0.02) discard;

    // Brown and grey wet liquid grime palette (sludge brown, wet mud brown, grey silt, dark wet grey).
    vec3 dark_mud   = vec3(0.16, 0.12, 0.09);
    vec3 warm_mud   = vec3(0.32, 0.23, 0.15);
    vec3 dark_grey  = vec3(0.22, 0.23, 0.24);
    vec3 silt_grey  = vec3(0.41, 0.40, 0.38);

    float mud_grey_mix = smoothstep(0.28, 0.72, n_coarse + wall_factor * 0.16);
    vec3 brown_tone = mix(dark_mud, warm_mud, swirl);
    vec3 grey_tone  = mix(dark_grey, silt_grey, n_detail);
    vec3 base_col   = mix(brown_tone, grey_tone, mud_grey_mix);

    // Wet liquid surface shading with subtle ripple sheen and specular glint.
    vec3 ref = abs(N.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(ref, N));
    vec3 B = cross(N, T);
    float ripple_u = (n_detail - 0.5) * 0.32;
    float ripple_v = (n_coarse - 0.5) * 0.32;
    vec3 n_wet = normalize(N + T * ripple_u + B * ripple_v);

    vec3 V = normalize(u_cam_pos - v_world_pos);
    vec3 L = normalize(vec3(0.35, 0.88, 0.30));
    vec3 H = normalize(L + V);
    float ndotl = max(dot(n_wet, L), 0.0);
    float spec = pow(max(dot(n_wet, H), 0.0), 24.0);

    vec3 col = base_col * (0.68 + 0.42 * ndotl);
    col += vec3(0.76, 0.78, 0.80) * (spec * 0.34);

    // Freshly washed wet edge / soapy rinse highlight right at the receding boundary.
    float wash_rim = smoothstep(0.02, 0.26, cov) * (1.0 - smoothstep(0.26, 0.62, cov));
    col = mix(col, vec3(0.76, 0.84, 0.88), wash_rim * 0.38);

    float alpha = cov * mix(0.86, 0.93, smoothstep(0.35, 0.85, swirl));
    o_color = vec4(clamp(col, 0.0, 1.0), alpha);
}
)GLSL";

inline constexpr const char* kSprayVert = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform mat4 u_mvp;

layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_uv_seed;

out vec2 v_uv;
out float v_seed;

void main() {
    v_uv = a_uv_seed.xy;
    v_seed = a_uv_seed.z;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

inline constexpr const char* kSprayFrag = R"GLSL(#version 300 es
precision highp float;
precision highp int;

in vec2 v_uv;
in float v_seed;

out vec4 o_color;

void main() {
    float r = length(v_uv);
    float a = atan(v_uv.y, v_uv.x);
    float lobe = 0.09 * sin(3.0 * a + v_seed) + 0.05 * cos(5.0 * a - 1.4 * v_seed);
    float re = r / (0.90 + lobe);
    if (re > 1.0) discard;

    float z = sqrt(max(0.05, 1.0 - re * re));
    vec3 n3 = normalize(vec3(v_uv.x, v_uv.y, z));
    vec3 L = normalize(vec3(0.28, 0.75, 0.60));
    vec3 H = normalize(L + vec3(0.0, 0.0, 1.0));
    float spec = pow(max(dot(n3, H), 0.0), 16.0);

    vec3 water = mix(vec3(0.60, 0.86, 0.98), vec3(0.92, 0.98, 1.0), z * 0.65);
    water += vec3(1.0) * (spec * 0.55);
    float alpha = 0.78 * smoothstep(1.0, 0.52, re);
    o_color = vec4(clamp(water, 0.0, 1.0), alpha);
}
)GLSL";

}  // namespace thps::experiments::powerwash
