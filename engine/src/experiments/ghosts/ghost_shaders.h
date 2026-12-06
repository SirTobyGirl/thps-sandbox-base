// Strict GLSL ES 3.00 (#version 300 es) shaders for translucent fresnel-tinted ghost rendering.
#pragma once

namespace thps::experiments::ghosts {

inline constexpr const char* kGhostVert = R"GLSL(#version 300 es
precision highp float;
precision highp int;

layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;

uniform mat4 u_view_proj;
uniform mat4 u_model;

out vec3 v_world_pos;
out vec3 v_world_normal;

void main() {
    vec4 wp = u_model * vec4(a_pos, 1.0);
    v_world_pos = wp.xyz;
    v_world_normal = mat3(u_model) * a_normal;
    gl_Position = u_view_proj * wp;
}
)GLSL";

inline constexpr const char* kGhostFrag = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform vec3 u_cam_pos;
uniform vec4 u_tint; // rgb = ghost wave tint, a = base opacity

in vec3 v_world_pos;
in vec3 v_world_normal;

out vec4 o_color;

void main() {
    vec3 n = v_world_normal;
    float nlen = length(n);
    if (nlen > 0.001) {
        n = n / nlen;
    } else {
        vec3 fn = cross(dFdx(v_world_pos), dFdy(v_world_pos));
        float flen = length(fn);
        n = flen > 0.0001 ? fn / flen : vec3(0.0, 1.0, 0.0);
    }
    vec3 view_dir = u_cam_pos - v_world_pos;
    float vlen = length(view_dir);
    vec3 v = vlen > 0.0001 ? view_dir / vlen : vec3(0.0, 0.0, 1.0);
    float ndotv = abs(dot(n, v));
    float fresnel = pow(1.0 - clamp(ndotv, 0.0, 1.0), 2.2);
    float up_shade = 0.65 + 0.35 * clamp(n.y * 0.5 + 0.5, 0.0, 1.0);
    vec3 rim_rgb = mix(u_tint.rgb, vec3(1.0), 0.55);
    vec3 rgb = u_tint.rgb * up_shade + rim_rgb * (fresnel * 0.85);
    float alpha = clamp(u_tint.a * (0.42 + 0.58 * fresnel), 0.15, 0.92);
    o_color = vec4(rgb, alpha);
}
)GLSL";

}  // namespace thps::experiments::ghosts
