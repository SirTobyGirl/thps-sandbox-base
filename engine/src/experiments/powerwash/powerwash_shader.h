// Strict GLSL ES 3.00 shaders for THPS-Powerwash:
// 1) kGrimeVert / kGrimeFrag: multi-stain coating (Radioactive Chemical Waste, Wet Mud, Oil Grime,
//    and Multi-Color Graffiti) dissolving organically as `a_dirt` drops toward 0.
// 2) kSprayVert / kSprayFrag: pressurized foaming water jet streams, droplets, and draining ramp runoff.
// 3) kPhotoVert / kPhotoFrag: framed fullscreen helicopter timelapse photo playback at 100% clean.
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
layout(location = 3) in vec4 a_stain_w;

out vec3 v_world_pos;
out vec3 v_normal;
out float v_dirt;
out vec4 v_stain_w;

void main() {
    v_world_pos = a_pos;
    v_normal = a_normal;
    v_dirt = a_dirt;
    v_stain_w = a_stain_w;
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
in vec4 v_stain_w;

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
    vec3 sample_p = v_world_pos * 0.022;
    float n_coarse = pw_noise3(sample_p);
    float n_detail = pw_noise3(sample_p * 2.8 + vec3(n_coarse * 1.4, -n_coarse * 0.8, n_coarse * 1.1));
    float swirl = 0.60 * n_coarse + 0.40 * n_detail;

    // Organic ragged wash boundary as dirt dissolves from 1.0 -> 0.0.
    float mask = v_dirt + (n_detail - 0.5) * 0.34;
    float cov = smoothstep(0.14, 0.44, mask);
    if (cov < 0.02) discard;

    // Normalize 4-channel stain weights (Radioactive, Mud, Grime, Graffiti).
    vec4 sw = max(v_stain_w, vec4(0.0));
    float sw_sum = sw.x + sw.y + sw.z + sw.w;
    if (sw_sum < 0.001) {
        sw = vec4(0.0, 0.0, 1.0, 0.0);
    } else {
        sw /= sw_sum;
    }

    // 1. Radioactive Chemical Waste: glowing neon acid-green & yellow bubbling sludge!
    float bubble = smoothstep(0.58, 0.86, pw_noise3(v_world_pos * 0.095 + vec3(n_coarse * 1.6)));
    vec3 rad_dark = vec3(0.06, 0.26, 0.04);
    vec3 rad_mid  = vec3(0.24, 0.92, 0.14);
    vec3 rad_hot  = vec3(0.80, 1.00, 0.20);
    vec3 rad_col  = mix(rad_dark, rad_mid, smoothstep(0.18, 0.72, swirl));
    rad_col = mix(rad_col, rad_hot, bubble * 0.72);

    // 2. Wet Mud: rich dark brown & warm earthy clay sludge!
    vec3 mud_dark = vec3(0.15, 0.09, 0.05);
    vec3 mud_warm = vec3(0.38, 0.24, 0.12);
    vec3 mud_col  = mix(mud_dark, mud_warm, smoothstep(0.20, 0.82, swirl));

    // 3. Oil Grime: dark charcoal-grey industrial grease & soot!
    vec3 grime_dark = vec3(0.11, 0.12, 0.14);
    vec3 grime_silt = vec3(0.33, 0.33, 0.31);
    vec3 grime_col  = mix(grime_dark, grime_silt, n_detail);

    // 4. Graffiti: bold multi-color street-art spray-paint strokes with black outlines!
    vec3 gp = v_world_pos * 0.017;
    float g1 = pw_noise3(gp + vec3(0.0, 0.0, 4.1));
    float g2 = pw_noise3(gp * 2.1 + vec3(g1 * 2.4, 1.3, -g1 * 1.9));
    float stroke_edge = abs(g2 - 0.50);
    vec3 tag_magenta = vec3(0.95, 0.12, 0.62);
    vec3 tag_cyan    = vec3(0.06, 0.84, 0.98);
    vec3 tag_orange  = vec3(1.00, 0.46, 0.06);
    vec3 tag_lime    = vec3(0.46, 0.96, 0.16);
    vec3 graf_a = mix(tag_magenta, tag_cyan, smoothstep(0.32, 0.68, g1));
    vec3 graf_b = mix(tag_orange, tag_lime, smoothstep(0.28, 0.72, n_detail));
    vec3 graf_col = mix(graf_a, graf_b, smoothstep(0.42, 0.58, g2));
    float outline = 1.0 - smoothstep(0.025, 0.075, stroke_edge);
    graf_col = mix(graf_col, vec3(0.06, 0.06, 0.08), outline * 0.85);

    vec3 base_col = rad_col * sw.x + mud_col * sw.y + grime_col * sw.z + graf_col * sw.w;

    // Wet surface ripple normal & lighting (graffiti is drier/matte; radioactive glows!).
    vec3 ref = abs(N.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(ref, N));
    vec3 B = cross(N, T);
    float ripple_u = (n_detail - 0.5) * 0.30;
    float ripple_v = (n_coarse - 0.5) * 0.30;
    vec3 n_wet = normalize(N + T * ripple_u + B * ripple_v);

    vec3 V = normalize(u_cam_pos - v_world_pos);
    vec3 L = normalize(vec3(0.35, 0.88, 0.30));
    vec3 H = normalize(L + V);
    float ndotl = max(dot(n_wet, L), 0.0);
    float spec = pow(max(dot(n_wet, H), 0.0), 22.0);

    float wetness = sw.x * 0.44 + sw.y * 0.34 + sw.z * 0.40 + sw.w * 0.08;
    vec3 spec_tint = mix(vec3(0.78, 0.84, 0.88), vec3(0.60, 1.00, 0.45), sw.x);
    // Subtle iridescent oil rainbow highlight on grime patches.
    vec3 oil_sheen = vec3(0.55 + 0.45 * sin(swirl * 12.0), 0.55 + 0.45 * sin(swirl * 12.0 + 2.1), 0.55 + 0.45 * sin(swirl * 12.0 + 4.2));
    spec_tint = mix(spec_tint, oil_sheen, sw.z * 0.55);

    vec3 col = base_col * (0.70 + 0.40 * ndotl);
    col += spec_tint * (spec * wetness);
    // Emissive radioactive glow so toxic chemical pools pop unmistakably!
    col += vec3(0.14, 0.36, 0.05) * sw.x * (0.55 + 0.45 * bubble);

    // Freshly washed soapy rinse edge right at the receding boundary.
    float wash_rim = smoothstep(0.02, 0.25, cov) * (1.0 - smoothstep(0.25, 0.60, cov));
    col = mix(col, vec3(0.80, 0.90, 0.96), wash_rim * 0.42);

    float alpha = cov * mix(0.88, 0.95, smoothstep(0.32, 0.85, swirl));
    o_color = vec4(clamp(col, 0.0, 1.0), alpha);
}
)GLSL";

inline constexpr const char* kSprayVert = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform mat4 u_mvp;

layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_uv_seed_alpha;

out vec2 v_uv;
out float v_seed;
out float v_alpha;

void main() {
    v_uv = a_uv_seed_alpha.xy;
    v_seed = a_uv_seed_alpha.z;
    v_alpha = a_uv_seed_alpha.w;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

inline constexpr const char* kSprayFrag = R"GLSL(#version 300 es
precision highp float;
precision highp int;

in vec2 v_uv;
in float v_seed;
in float v_alpha;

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

    vec3 water = mix(vec3(0.56, 0.84, 0.98), vec3(0.92, 0.98, 1.0), z * 0.68);
    water += vec3(1.0) * (spec * 0.58);
    float alpha = 0.78 * v_alpha * smoothstep(1.0, 0.48, re);
    if (alpha < 0.01) discard;
    o_color = vec4(clamp(water, 0.0, 1.0), alpha);
}
)GLSL";

inline constexpr const char* kPhotoVert = R"GLSL(#version 300 es
precision highp float;
precision highp int;

layout(location = 0) in vec2 a_ndc;
layout(location = 1) in vec2 a_uv;

out vec2 v_uv;

void main() {
    v_uv = a_uv;
    gl_Position = vec4(a_ndc, 0.0, 1.0);
}
)GLSL";

inline constexpr const char* kPhotoFrag = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform sampler2D u_photo;

in vec2 v_uv;

out vec4 o_color;

void main() {
    // Crisp dark border frame around the helicopter snapshot.
    float border = 0.022;
    if (v_uv.x < border || v_uv.x > 1.0 - border || v_uv.y < border || v_uv.y > 1.0 - border) {
        o_color = vec4(0.08, 0.11, 0.15, 0.95);
        return;
    }
    vec2 inner = (v_uv - vec2(border)) / (1.0 - 2.0 * border);
    vec3 c = texture(u_photo, inner).rgb;
    o_color = vec4(c, 1.0);
}
)GLSL";

}  // namespace thps::experiments::powerwash
