// The portal shaders (strict GLSL ES 3.00), embedded here so the experiment needs no change to the core shader list.
// Compiled and linked by tests/portal_gl_headless.cpp in a real ES 3.0 context.
#pragma once
namespace thps::experiments::portal {
inline constexpr const char* kPortalVert = R"GLSL(#version 300 es
// Portal quads and orbs (GLSL ES 3.00): an upright oval spanned by two world-space axes around a centre.
precision highp float;
precision highp int;

uniform mat4 u_mvp;
uniform vec3 u_center;
uniform vec3 u_axis_x; // half width along the portal's tangent (or the camera right for an orb)
uniform vec3 u_axis_y; // half height (or the camera up)

out vec2 v_local;

void main() {
    // Triangle strip of four corners from gl_VertexID: (-1,-1) (1,-1) (-1,1) (1,1).
    vec2 c = vec2(float(gl_VertexID & 1) * 2.0 - 1.0, float((gl_VertexID >> 1) & 1) * 2.0 - 1.0);
    v_local = c;
    gl_Position = u_mvp * vec4(u_center + u_axis_x * c.x + u_axis_y * c.y, 1.0);
}
)GLSL";
inline constexpr const char* kPortalFrag = R"GLSL(#version 300 es
// Portal quads and orbs (GLSL ES 3.00). Mode 0: the oval shows the other side, sampled from the portal's offscreen target in
// screen space (gl_FragCoord.xy / u_viewport_size), with a glowing colour-coded rim. Mode 1: a solid glowing oval (a portal seen
// from inside another portal's view, an unlinked portal, an orb).
precision highp float;
precision highp int;

uniform sampler2D u_tex;
uniform vec2 u_viewport_origin;
uniform vec2 u_viewport_size;
uniform vec3 u_color;
uniform int u_mode;

in vec2 v_local;
out vec4 o_color;

void main() {
    if (u_mode == 2) {
        vec4 t = texture(u_tex, vec2(v_local.x * 0.5 + 0.5, 0.5 - v_local.y * 0.5));
        if (t.a < 0.05) {
            discard;
        }
        o_color = vec4(t.rgb * u_color, t.a);
        return;
    }
    float r = length(v_local);
    if (r > 1.0) {
        discard; // elliptical mask
    }
    float edge = 1.0 - smoothstep(0.96, 1.0, r);
    float rim = smoothstep(0.78, 0.9, r);
    vec3 glow = u_color * (1.0 + 0.6 * smoothstep(0.9, 1.0, r));
    vec3 rgb;
    if (u_mode == 0) {
        vec3 seen = texture(u_tex, (gl_FragCoord.xy - u_viewport_origin) / u_viewport_size).rgb;
        rgb = mix(seen, glow, rim);
    } else {
        rgb = mix(u_color * 0.35, glow, smoothstep(0.35, 0.9, r));
    }
    o_color = vec4(rgb, edge);
}
)GLSL";
}  // namespace thps::experiments::portal
