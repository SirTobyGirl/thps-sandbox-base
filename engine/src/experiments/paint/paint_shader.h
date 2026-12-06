// Strict GLSL ES 3.00 shaders for THPS-Paint thick falling fluid and surface paint layer.
// No desktop-only constructs: no gl_ClipDistance, no dual-source blending, no extensions, #version 300 es only.
#pragma once

namespace thps::experiments::paint {

inline constexpr const char* kPaintVert = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform mat4 u_mvp;

layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec3 a_color;
layout(location = 3) in vec4 a_uv_seed_mode;

out vec3 v_world_pos;
out vec3 v_normal;
out vec3 v_color;
out vec2 v_uv;
out float v_seed;
out float v_mode;

void main() {
    v_world_pos = a_pos;
    v_normal = a_normal;
    v_color = a_color;
    v_uv = a_uv_seed_mode.xy;
    v_seed = a_uv_seed_mode.z;
    v_mode = a_uv_seed_mode.w;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

inline constexpr const char* kPaintFrag = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform vec3 u_cam_pos;

in vec3 v_world_pos;
in vec3 v_normal;
in vec3 v_color;
in vec2 v_uv;
in float v_seed;
in float v_mode;

out vec4 o_color;

void main() {
    float r = length(v_uv);
    float a = atan(v_uv.y, v_uv.x);

    if (v_mode < 0.5) {
        // Surface fluid coat: organic puddle outline with glossy raised meniscus over the level texture.
        float lobe = 0.11 * sin(3.0 * a + v_seed)
                   + 0.06 * cos(5.0 * a - 1.7 * v_seed)
                   + 0.04 * sin(7.0 * a + 2.3 * v_seed);
        float re = r / (0.87 + lobe);
        if (re > 1.0) discard;

        vec3 N = normalize(v_normal);
        vec3 ref = abs(N.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        vec3 T = normalize(cross(ref, N));
        vec3 B = cross(N, T);
        float rim_slope = smoothstep(0.62, 0.96, re) * 0.42;
        vec3 n_fluid = normalize(N + (T * v_uv.x + B * v_uv.y) * rim_slope);

        vec3 V = normalize(u_cam_pos - v_world_pos);
        vec3 L = normalize(vec3(0.35, 0.88, 0.30));
        vec3 H = normalize(L + V);
        float ndotl = max(dot(n_fluid, L), 0.0);
        float spec = pow(max(dot(n_fluid, H), 0.0), 28.0);
        float dome = clamp(1.0 - re * re, 0.0, 1.0);
        float edge_dark = smoothstep(0.84, 0.99, re);

        vec3 col = v_color * (0.82 + 0.20 * ndotl + 0.05 * dome);
        col = mix(col, col * 0.64, edge_dark * 0.45);
        col += vec3(0.95, 0.97, 1.0) * (spec * 0.42);
        float alpha = 0.88 * smoothstep(1.0, 0.72, re);
        o_color = vec4(clamp(col, 0.0, 1.0), alpha);
    } else if (v_mode < 1.5) {
        // Falling 3D thick fluid glob pouring out the tail of the skateboard.
        float lobe = 0.08 * sin(3.0 * a + v_seed) + 0.05 * cos(5.0 * a - 1.3 * v_seed);
        float re = r / (0.90 + lobe);
        if (re > 1.0) discard;

        float z = sqrt(max(0.04, 1.0 - re * re));
        vec3 n3 = normalize(vec3(v_uv.x, v_uv.y, z));
        vec3 L = normalize(vec3(0.30, 0.72, 0.62));
        vec3 H = normalize(L + vec3(0.0, 0.0, 1.0));
        float ndotl = max(dot(n3, L), 0.0);
        float spec = pow(max(dot(n3, H), 0.0), 18.0);
        float rim = pow(1.0 - z, 2.0);

        vec3 col = v_color * (0.64 + 0.42 * ndotl);
        col = mix(col, col * 0.55, rim * 0.55);
        col += vec3(0.96, 0.98, 1.0) * (spec * 0.65);
        float alpha = 0.96 * smoothstep(1.0, 0.84, re);
        o_color = vec4(clamp(col, 0.0, 1.0), alpha);
    } else {
        // 3D glossy spinning Paint Can collectable (opaque solid with metallic specular + vibrant Fresnel rim).
        vec3 N = normalize(v_normal);
        vec3 V = normalize(u_cam_pos - v_world_pos);
        vec3 L = normalize(vec3(0.35, 0.85, 0.40));
        vec3 H = normalize(L + V);
        float ndotl = max(dot(N, L), 0.0);
        float spec = pow(max(dot(N, H), 0.0), 32.0);
        float fresnel = pow(1.0 - max(dot(N, V), 0.0), 2.4);

        vec3 col = v_color * (0.52 + 0.58 * ndotl);
        col += v_color * (fresnel * 0.55);
        col += vec3(1.0, 1.0, 1.0) * (spec * 0.72);
        o_color = vec4(clamp(col, 0.0, 1.0), 1.0);
    }
}
)GLSL";

}  // namespace thps::experiments::paint
