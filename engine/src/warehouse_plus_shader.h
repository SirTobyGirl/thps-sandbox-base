// Strict GLSL ES 3.00 shaders for Warehouse + realistic lighting, shadow mapping,
// volumetric window god-rays, and procedural burning fire barrels.
// Zero desktop-only constructs: #version 300 es only, no gl_ClipDistance, no extensions.
#pragma once

namespace thps::whp_shaders {

// ---- 1. Depth-only shadow map pass (renders opaque level, fire barrels, and skinned characters) ----
inline constexpr const char* kShadowVert = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform mat4 u_light_vp;

layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;

out vec2 v_uv;

void main() {
    v_uv = a_uv;
    gl_Position = u_light_vp * vec4(a_pos, 1.0);
}
)GLSL";

inline constexpr const char* kShadowFrag = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform sampler2D u_tex;
uniform int u_textured;

in vec2 v_uv;

void main() {
    if (u_textured != 0) {
        vec4 t = texture(u_tex, v_uv);
        if (t.a < 0.25) {
            discard;
        }
    }
}
)GLSL";

// ---- 2. Physically-based realistic lighting pass (level geometry, barrels, and characters) ----
inline constexpr const char* kLitVert = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform mat4 u_mvp;
uniform int u_is_character;

layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;
layout(location = 3) in vec3 a_normal;
layout(location = 4) in vec2 a_emissive_ao; // x = emissive strength (0..1), y = ambient occlusion (0..1)
layout(location = 5) in vec4 a_vis0;        // raytraced visibility to lights 0..3 (fire barrels)
layout(location = 6) in vec4 a_vis1;        // raytraced visibility to lights 4..6 + window sky fill (w)

out vec2 v_uv;
out vec4 v_color;
out float v_depth;
out vec3 v_world;
out vec3 v_normal;
out vec2 v_emissive_ao;
out vec4 v_vis0;
out vec4 v_vis1;

void main() {
    v_uv = a_uv;
    v_color = a_color;
    v_world = a_pos;
    if (u_is_character != 0) {
        v_normal = vec3(0.0, 1.0, 0.0);
        v_emissive_ao = vec2(0.0, 1.0);
        v_vis0 = vec4(1.0);
        v_vis1 = vec4(1.0);
    } else {
        v_normal = a_normal;
        v_emissive_ao = a_emissive_ao;
        v_vis0 = a_vis0;
        v_vis1 = a_vis1;
    }
    gl_Position = u_mvp * vec4(a_pos, 1.0);
    v_depth = gl_Position.w;
}
)GLSL";

inline constexpr const char* kLitFrag = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform sampler2D u_tex;
uniform sampler2D u_shadow_atlas;
uniform int u_textured;
uniform int u_pass;          // 0 = opaque, 1 = semi STP-clear, 2 = semi STP-blended
uniform int u_is_character;  // 1 when drawing skinned skater(s)
uniform int u_is_barrel;     // 1 when drawing procedural rusted steel barrel
uniform vec3 u_fog;
uniform vec3 u_fog_color;
uniform vec4 u_clip_plane;
uniform vec3 u_cam_pos;
uniform float u_time;

// Shadow-mapped window portals & lamp spotlight (4 tiles in a 2x2 2048x2048 depth atlas).
// Slots 0..2 = sunlit industrial windows; Slot 3 = overhead pendant lamp spotlight.
uniform int u_shadow_count;
uniform mat4 u_shadow_vp[4];
uniform vec4 u_shadow_tile[4];      // xy = atlas uv origin, zw = atlas uv size
uniform vec4 u_shadow_dir_type[4];  // xyz = light direction (from surface toward light), w = 0 window, 1 spot
uniform vec4 u_shadow_col_int[4];   // rgb = linear color, a = intensity
uniform vec4 u_window_pos_rad[4];   // xyz = window/lamp world pos, w = sky-fill radius

// Dynamic flickering point & spot lights (0..3 = fire barrels, 4 = furnace grate fire,
// 5 = start-room lamp, 6 = hanging pendant lamp, 7 = optional fill/extra light).
uniform int u_light_count;
uniform vec4 u_light_pos_rad[8];    // xyz = world pos, w = max radius
uniform vec4 u_light_col_int[8];    // rgb = linear color, a = intensity
uniform vec4 u_light_dir_cone[8];   // xyz = spot forward dir (unit), w = cos(outer_angle) (<= -1.0 for omnidirectional)

in vec2 v_uv;
in vec4 v_color;
in float v_depth;
in vec3 v_world;
in vec3 v_normal;
in vec2 v_emissive_ao;
in vec4 v_vis0;
in vec4 v_vis1;

out vec4 o_color;

float sample_shadow_pcf(int idx, vec3 world_pos, vec3 N, vec3 L, out vec2 proj_uv, out float in_frustum) {
    vec4 clip = u_shadow_vp[idx] * vec4(world_pos + N * 10.0, 1.0);
    in_frustum = 0.0;
    proj_uv = vec2(0.0);
    if (clip.w <= 0.001) return 0.0;
    vec3 ndc = clip.xyz / clip.w;
    vec2 uv = ndc.xy * 0.5 + 0.5;
    float z = ndc.z * 0.5 + 0.5;
    if (uv.x <= 0.01 || uv.x >= 0.99 || uv.y <= 0.01 || uv.y >= 0.99 || z <= 0.001 || z >= 0.999) {
        return 0.0;
    }
    in_frustum = 1.0;
    proj_uv = uv;

    // Slope-scaled depth bias prevents shadow acne on steep walls & ramps.
    float ndotl = max(dot(N, L), 0.0);
    float bias = max(0.0018 * (1.0 - ndotl), 0.00055);
    vec4 tile = u_shadow_tile[idx];
    vec2 texel = vec2(1.0 / 1024.0);

    float lit = 0.0;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            vec2 sample_uv = tile.xy + clamp(uv + vec2(float(dx), float(dy)) * texel * 1.35, vec2(0.002), vec2(0.998)) * tile.zw;
            float d = texture(u_shadow_atlas, sample_uv).r;
            lit += (z - bias <= d) ? 1.0 : 0.0;
        }
    }
    return lit / 9.0;
}

// Industrial gridded window mullion cookie pattern (matches Warehouse's 4x5 window panes).
float window_mullion_mask(vec2 uv) {
    // Soft outer window frame vignette.
    vec2 edge = smoothstep(vec2(0.02), vec2(0.08), uv) * smoothstep(vec2(0.02), vec2(0.08), vec2(1.0) - uv);
    float frame = edge.x * edge.y;
    // Gridded mullion bars (4 columns x 5 rows), slightly softened by distance.
    float gx = abs(fract(uv.x * 4.0) - 0.5);
    float gy = abs(fract(uv.y * 5.0) - 0.5);
    float bar_x = smoothstep(0.41, 0.47, gx);
    float bar_y = smoothstep(0.41, 0.47, gy);
    float panes = 1.0 - 0.58 * max(bar_x, bar_y);
    return frame * panes;
}

vec3 aces_tonemap(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

void main() {
    if (dot(vec4(v_world, 1.0), u_clip_plane) < 0.0) {
        discard;
    }

    vec3 base_srgb;
    float stp = 1.0;
    if (u_textured != 0) {
        vec4 t = texture(u_tex, v_uv);
        if (t.a < 0.25) {
            discard;
        }
        stp = (t.a < 0.75) ? 1.0 : 0.0;
        // Strip ALL unnatural baked PS1 vertex lighting: use pure texture albedo!
        // For characters, keep subtle tint variation if untextured or tinted, else pure texture.
        base_srgb = t.rgb;
    } else if (u_is_barrel != 0) {
        base_srgb = v_color.rgb;
    } else {
        // Untextured level geometry: neutralize unnatural baked overbright while preserving dark material hue.
        base_srgb = (v_emissive_ao.x > 0.5) ? v_color.rgb : clamp(v_color.rgb * 1.15, vec3(0.06), vec3(0.62));
    }

    if (u_pass == 1 && stp > 0.5) discard;
    if (u_pass == 2 && stp < 0.5) discard;

    // Linearize albedo for physically accurate lighting math.
    vec3 albedo = pow(max(base_srgb, vec3(0.0005)), vec3(2.2));

    // Compute world normal: use screen-space geometric normal for skinned characters, smoothed vertex normal for level/barrels.
    vec3 N;
    if (u_is_character != 0) {
        vec3 dpdx = dFdx(v_world);
        vec3 dpdy = dFdy(v_world);
        vec3 gn = cross(dpdx, dpdy);
        float gl2 = dot(gn, gn);
        N = (gl2 > 1e-8) ? normalize(gn) : vec3(0.0, 1.0, 0.0);
        // Ensure character normal faces the viewer for double-sided PS1 character triangles.
        vec3 to_cam = u_cam_pos - v_world;
        if (dot(N, to_cam) < 0.0) N = -N;
    } else {
        float nl2 = dot(v_normal, v_normal);
        N = (nl2 > 1e-6) ? normalize(v_normal) : vec3(0.0, 1.0, 0.0);
    }

    vec3 V = normalize(u_cam_pos - v_world);
    float ao = mix(0.28, 1.0, clamp(v_emissive_ao.y, 0.0, 1.0));
    float emissive = v_emissive_ao.x;

    // Surface roughness heuristic: floors/ramps & steel barrels catch subtle specular sheen; brick walls stay matte.
    float lum = dot(base_srgb, vec3(0.299, 0.587, 0.114));
    float shininess = (u_is_barrel != 0) ? 28.0 : mix(14.0, 34.0, smoothstep(0.35, 0.85, N.y));
    float spec_strength = (u_is_barrel != 0) ? 0.32 : ((u_is_character != 0) ? 0.18 : mix(0.06, 0.22, smoothstep(0.35, 0.85, N.y)) * (0.65 + 0.55 * lum));

    // Near-zero dark indoor residual (no unnatural flat room light!).
    vec3 total_light = vec3(0.015, 0.017, 0.024) * ao;
    if (u_is_character != 0) {
        // Subtle indirect sky/floor bounce on the skater so silhouette reads cleanly in shadow.
        float hemi = 0.5 + 0.5 * N.y;
        total_light += mix(vec3(0.05, 0.04, 0.03), vec3(0.07, 0.09, 0.12), hemi);
    }
    vec3 total_spec = vec3(0.0);

    // ---- A. Shadow-mapped window sunbeams & overhead pendant spotlight ----
    for (int i = 0; i < 4; ++i) {
        if (i >= u_shadow_count) break;
        vec3 L_dir = normalize(u_shadow_dir_type[i].xyz);
        float is_spot = u_shadow_dir_type[i].w;
        vec3 lcol = u_shadow_col_int[i].rgb * u_shadow_col_int[i].a;

        vec2 puv;
        float in_f;
        float shadow = sample_shadow_pcf(i, v_world, N, L_dir, puv, in_f);
        if (in_f > 0.5) {
            float ndotl = max(dot(N, L_dir), 0.0);
            float cookie = 1.0;
            float atten = 1.0;
            if (is_spot < 0.5) {
                // Window portal: rectangular frame + gridded mullion shadows + gentle distance falloff.
                cookie = window_mullion_mask(puv);
                float dist = length(u_window_pos_rad[i].xyz - v_world);
                atten = 1.0 / (1.0 + (dist / 6200.0) * (dist / 6200.0));
            } else {
                // Circular pendant spotlight cone.
                vec2 d2 = (puv - vec2(0.5)) * 2.0;
                float r2 = dot(d2, d2);
                cookie = 1.0 - smoothstep(0.45, 0.96, r2);
                float dist = length(u_window_pos_rad[i].xyz - v_world);
                atten = 1.0 / (1.0 + (dist / 1800.0) * (dist / 1800.0));
            }
            float contrib = shadow * cookie * atten;
            total_light += lcol * (ndotl * contrib);
            if (ndotl > 0.0 && contrib > 0.01) {
                vec3 H = normalize(L_dir + V);
                float sp = pow(max(dot(N, H), 0.0), shininess);
                total_spec += lcol * (sp * spec_strength * contrib);
            }
        }

        // Broad soft sky-portal diffuse light entering from each window + warm indirect bounce off the sunlit floor.
        if (is_spot < 0.5) {
            vec3 to_win = u_window_pos_rad[i].xyz - v_world;
            float dist = length(to_win);
            float rad = max(u_window_pos_rad[i].w, 1.0);
            if (dist < rad && dist > 1.0) {
                vec3 lw = to_win / dist;
                // Check surface is on the interior side of the window portal (orientation-independent).
                float portal_facing = clamp(dot(lw, L_dir) * 0.70 + 0.42, 0.0, 1.0);
                float fall = clamp(1.0 - dist / rad, 0.0, 1.0);
                float att = (fall * fall) / (1.0 + (dist / 3600.0) * (dist / 3600.0));
                float wrap_ndotl = clamp(dot(N, lw) * 0.55 + 0.45, 0.0, 1.0);
                float sky_vis = (u_is_character != 0) ? 0.90 : mix(0.32, 1.0, v_vis1.w);
                // Cool sky-blue daylight entering through the window + warm bounced light radiating off sunlit floor patches.
                vec3 sky_col = vec3(0.42, 0.58, 0.84) * 0.58;
                vec3 bounce_col = vec3(0.68, 0.55, 0.38) * 0.36 * clamp(0.62 - 0.38 * N.y, 0.0, 1.0);
                total_light += (sky_col * wrap_ndotl + bounce_col) * (portal_facing * att * ao * sky_vis);
            }
        }
    }

    // ---- B. Dynamic flickering fire barrels, furnace grate & room lamps ----
    for (int i = 0; i < 8; ++i) {
        if (i >= u_light_count) break;
        vec3 lpos = u_light_pos_rad[i].xyz;
        float rad = u_light_pos_rad[i].w;
        vec3 to_l = lpos - v_world;
        float dist = length(to_l);
        if (dist >= rad || dist < 0.5) continue;

        vec3 L = to_l / dist;
        float spot_cos = u_light_dir_cone[i].w;
        float spot_att = 1.0;
        if (spot_cos > -0.95) {
            float d_cos = dot(-L, normalize(u_light_dir_cone[i].xyz));
            spot_att = smoothstep(spot_cos, min(spot_cos + 0.28, 0.99), d_cos);
            if (spot_att <= 0.001) continue;
        }

        // Smooth windowed physical inverse-square attenuation.
        float ratio = dist / rad;
        float win = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
        float inv_sq = 1.0 / (1.0 + (dist / (rad * 0.30)) * (dist / (rad * 0.30)));
        float att = win * win * inv_sq * spot_att;

        // Per-vertex raytraced static visibility keeps firelight from bleeding through solid walls & ramps!
        float vis = 1.0;
        if (u_is_character == 0 && u_is_barrel == 0) {
            if (i == 0) vis = v_vis0.x;
            else if (i == 1) vis = v_vis0.y;
            else if (i == 2) vis = v_vis0.z;
            else if (i == 3) vis = v_vis0.w;
            else if (i == 4) vis = v_vis1.x;
            else if (i == 5) vis = v_vis1.y;
            else if (i == 6) vis = v_vis1.z;
            else vis = 0.88;
            // Subtle warm indirect fire bounce near corners & walls.
            vis = mix(0.11 * ao, 1.0, vis);
        }

        float ndotl = max(dot(N, L), 0.0);
        // Gentle wrap term for warm firelight scattering off rough brick/wood near the flames.
        float wrap = max((dot(N, L) + 0.18) / 1.18, 0.0);
        float diff = mix(ndotl, wrap, 0.25);
        vec3 lcol = u_light_col_int[i].rgb * u_light_col_int[i].a;

        total_light += lcol * (diff * att * vis);
        if (ndotl > 0.0) {
            vec3 H = normalize(L + V);
            float sp = pow(max(dot(N, H), 0.0), shininess);
            total_spec += lcol * (sp * spec_strength * att * vis);
        }
    }

    vec3 linear_rgb = albedo * total_light + total_spec;

    // ---- C. Physically glowing emissive surfaces (sunlit window glass, glowing coals, bulbs, hazard beacons) ----
    if (emissive > 0.01) {
        vec3 em_col = pow(max(base_srgb, vec3(0.02)), vec3(1.6));
        if (u_is_barrel != 0) {
            float pulse = 0.85 + 0.15 * sin(u_time * 9.5 + v_world.x * 0.04 + v_world.z * 0.04);
            linear_rgb += vec3(2.8, 0.85, 0.16) * emissive * pulse;
        } else if (u_textured != 0) {
            // Sunlit gridded windows blaze brightly; orange beacons glow warmly.
            linear_rgb = mix(linear_rgb, em_col * vec3(2.6, 2.35, 1.85), emissive);
        } else {
            // Bare glowing lamp bulbs.
            linear_rgb += em_col * 2.8 * emissive;
        }
    }

    // Filmic ACES tone mapping + sRGB gamma encode.
    vec3 rgb = aces_tonemap(linear_rgb);
    rgb = pow(rgb, vec3(1.0 / 2.2));

    if (u_fog.x > 0.5) {
        float k = clamp((v_depth - u_fog.y) / max(u_fog.z - u_fog.y, 1.0), 0.0, 1.0);
        rgb = mix(rgb, u_fog_color, k);
    }
    o_color = vec4(rgb, 1.0);
}
)GLSL";

// ---- 3. Volumetric Window Sunbeams with drifting dust motes (additive) ----
inline constexpr const char* kBeamVert = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform mat4 u_mvp;

layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec4 a_beam_uv; // x = across (0..1), y = along beam (0=window..1=floor), z = intensity, w = seed

out vec3 v_world;
out vec3 v_normal;
out vec4 v_beam_uv;

void main() {
    v_world = a_pos;
    v_normal = a_normal;
    v_beam_uv = a_beam_uv;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

inline constexpr const char* kBeamFrag = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform vec3 u_cam_pos;
uniform float u_time;
uniform vec4 u_clip_plane;

in vec3 v_world;
in vec3 v_normal;
in vec4 v_beam_uv;

out vec4 o_color;

float hash31(vec3 p) {
    vec3 q = fract(p * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yxz + 33.33);
    return fract((q.x + q.y) * q.z);
}

float noise3(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    vec3 u = f * f * (3.0 - 2.0 * f);
    float n000 = hash31(i + vec3(0.0, 0.0, 0.0));
    float n100 = hash31(i + vec3(1.0, 0.0, 0.0));
    float n010 = hash31(i + vec3(0.0, 1.0, 0.0));
    float n110 = hash31(i + vec3(1.0, 1.0, 0.0));
    float n001 = hash31(i + vec3(0.0, 0.0, 1.0));
    float n101 = hash31(i + vec3(1.0, 0.0, 1.0));
    float n011 = hash31(i + vec3(0.0, 1.0, 1.0));
    float n111 = hash31(i + vec3(1.0, 1.0, 1.0));
    return mix(
        mix(mix(n000, n100, u.x), mix(n010, n110, u.x), u.y),
        mix(mix(n001, n101, u.x), mix(n011, n111, u.x), u.y),
        u.z);
}

void main() {
    if (dot(vec4(v_world, 1.0), u_clip_plane) < 0.0) discard;

    vec3 V = normalize(u_cam_pos - v_world);
    vec3 N = normalize(v_normal);
    // Soft edge Fresnel fade prevents sharp silhouette lines on the light shaft volume.
    float edge_fade = pow(abs(dot(N, V)), 1.55);

    float across = v_beam_uv.x;
    float along = v_beam_uv.y;
    float strength = v_beam_uv.z;
    float seed = v_beam_uv.w;

    // Smooth entry near window and gradual atmospheric scatter dissipation toward the floor.
    float head = smoothstep(0.0, 0.07, along);
    float tail = pow(clamp(1.0 - along, 0.0, 1.0), 1.55);
    float side = smoothstep(0.0, 0.22, across) * smoothstep(1.0, 0.78, across);

    // Subtle striated rays from window mullions + slowly drifting dusty air.
    float streaks = 0.78 + 0.22 * sin(across * 25.1327 + seed);
    vec3 dust_p = v_world * 0.008 + vec3(u_time * 0.06, -u_time * 0.09, u_time * 0.04);
    float haze = 0.72 + 0.28 * noise3(dust_p);
    // Sparkly floating dust motes catching sunlight.
    float mote = smoothstep(0.84, 0.96, noise3(v_world * 0.045 + vec3(u_time * 0.14, u_time * 0.22, -u_time * 0.11)));

    // Camera distance fade so walking right through a sunbeam never blows out the screen.
    float cam_d = length(u_cam_pos - v_world);
    float near_fade = smoothstep(45.0, 260.0, cam_d);

    float alpha = head * tail * side * edge_fade * streaks * haze * near_fade * strength;
    vec3 col = vec3(1.0, 0.90, 0.68) * alpha + vec3(1.0, 0.95, 0.80) * (mote * head * tail * side * near_fade * strength * 0.45);
    if (dot(col, vec3(1.0)) < 0.001) discard;
    o_color = vec4(col, 1.0);
}
)GLSL";

// ---- 4. Procedural animated fire flames, warm glow halos & rising sparks (additive) ----
inline constexpr const char* kFireVert = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform mat4 u_mvp;
uniform vec3 u_cam_right;
uniform vec3 u_cam_up;
uniform float u_time;

layout(location = 0) in vec3 a_anchor;  // world-space fire base or ember spawn
layout(location = 1) in vec2 a_corner;  // quad corner in [-1..1]
layout(location = 2) in vec4 a_params;  // x = half_w, y = half_h, z = mode (0=flame, 1=halo, 2=ember), w = seed

out vec2 v_uv;
out vec3 v_world;
out float v_mode;
out float v_seed;
out float v_life;

void main() {
    float hw = a_params.x;
    float hh = a_params.y;
    float mode = a_params.z;
    float seed = a_params.w;

    vec3 center = a_anchor;
    float life = 0.0;
    vec3 pos;

    if (mode > 1.5) {
        // Rising ember spark cycling continuously upward with gentle helical swirl.
        life = fract(u_time * (0.38 + 0.22 * fract(seed * 3.17)) + fract(seed * 7.31));
        float angle = u_time * 2.4 + seed * 6.28318 + life * 5.0;
        float swirl_r = (6.0 + 18.0 * life) * (0.5 + 0.5 * fract(seed * 11.7));
        center += vec3(cos(angle) * swirl_r, life * 175.0, sin(angle) * swirl_r);
        float sz = hw * (1.0 - 0.65 * life);
        pos = center + u_cam_right * (a_corner.x * sz) + u_cam_up * (a_corner.y * sz);
    } else if (mode > 0.5) {
        // Soft camera-facing warm fire/lamp glow halo.
        float flick = 0.92 + 0.08 * sin(u_time * 11.3 + seed * 5.0) * cos(u_time * 7.1 + seed * 2.3);
        pos = center + u_cam_right * (a_corner.x * hw * flick) + u_cam_up * (a_corner.y * hh * flick);
    } else {
        // Cylindrical upright billboard flame anchored at the coal bed, swaying organically at the top.
        vec3 right_xz = normalize(vec3(u_cam_right.x, 0.0, u_cam_right.z) + vec3(1e-5, 0.0, 0.0));
        float h_frac = a_corner.y * 0.5 + 0.5;
        float sway = (sin(u_time * 7.8 + seed * 4.1) * 6.5 + cos(u_time * 13.1 + seed * 9.7) * 3.2) * h_frac * h_frac;
        float stretch = 0.92 + 0.14 * sin(u_time * 10.7 + seed * 6.3);
        pos = center + right_xz * (a_corner.x * hw + sway) + vec3(0.0, h_frac * hh * 2.0 * stretch, 0.0);
    }

    v_uv = a_corner * 0.5 + 0.5;
    v_world = pos;
    v_mode = mode;
    v_seed = seed;
    v_life = life;
    gl_Position = u_mvp * vec4(pos, 1.0);
}
)GLSL";

inline constexpr const char* kFireFrag = R"GLSL(#version 300 es
precision highp float;
precision highp int;

uniform float u_time;
uniform vec4 u_clip_plane;

in vec2 v_uv;
in vec3 v_world;
in float v_mode;
in float v_seed;
in float v_life;

out vec4 o_color;

float fhash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float fnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(
        mix(fhash(i + vec2(0.0, 0.0)), fhash(i + vec2(1.0, 0.0)), u.x),
        mix(fhash(i + vec2(0.0, 1.0)), fhash(i + vec2(1.0, 1.0)), u.x),
        u.y);
}

float fbm(vec2 p) {
    float v = 0.0;
    float a = 0.55;
    for (int i = 0; i < 4; ++i) {
        v += a * fnoise(p);
        p = p * 2.05 + vec2(1.7, -2.3);
        a *= 0.5;
    }
    return v;
}

void main() {
    if (dot(vec4(v_world, 1.0), u_clip_plane) < 0.0) discard;

    if (v_mode > 1.5) {
        // Glowing rising ember spark.
        vec2 d = v_uv * 2.0 - 1.0;
        float r = length(d);
        if (r > 1.0) discard;
        float glow = pow(1.0 - r, 2.2);
        float fade = smoothstep(0.0, 0.10, v_life) * smoothstep(1.0, 0.55, v_life);
        float twinkle = 0.65 + 0.35 * sin(u_time * 18.0 + v_seed * 23.0);
        vec3 col = mix(vec3(1.0, 0.35, 0.05), vec3(1.0, 0.88, 0.45), glow) * (glow * fade * twinkle * 1.4);
        o_color = vec4(col, 1.0);
        return;
    }

    if (v_mode > 0.5) {
        // Soft radial warm atmospheric fire/lamp glow halo.
        vec2 d = v_uv * 2.0 - 1.0;
        float r = length(d);
        if (r > 1.0) discard;
        float fall = pow(1.0 - r, 2.8);
        vec3 col = mix(vec3(0.95, 0.32, 0.06), vec3(1.0, 0.72, 0.30), fall) * (fall * 0.24);
        o_color = vec4(col, 1.0);
        return;
    }

    // Procedural licking turbulent flame!
    float x = (v_uv.x - 0.5) * 2.0;
    float y = v_uv.y; // 0 = base at coals, 1 = flame tip

    // Rising turbulent distortion.
    float t = u_time * 3.4 + v_seed * 17.3;
    float n1 = fbm(vec2(x * 2.1 + v_seed * 3.7, y * 3.2 - t));
    float n2 = fbm(vec2(x * 4.4 - v_seed * 2.1, y * 5.6 - t * 1.65));
    float turb = (n1 * 0.65 + n2 * 0.35) - 0.5;

    // Taper flame smoothly from wide round base to flickering narrow tongues at top.
    float width = mix(0.88, 0.08, pow(y, 0.85));
    float dist_x = abs(x + turb * (0.42 + 0.65 * y)) / max(width, 0.05);
    float shape = 1.0 - dist_x * dist_x;
    shape *= smoothstep(0.0, 0.14, y) * smoothstep(1.0, 0.18, y + turb * 0.48);

    float intensity = clamp(shape * (0.95 + 0.75 * n2), 0.0, 1.0);
    if (intensity < 0.03) discard;

    // Physically plausible blackbody flame gradient: white-yellow core -> rich orange -> deep red edge.
    vec3 deep_red   = vec3(0.85, 0.12, 0.01);
    vec3 hot_orange = vec3(1.00, 0.48, 0.06);
    vec3 bright_yel = vec3(1.00, 0.92, 0.48);
    vec3 white_core = vec3(1.00, 0.98, 0.88);

    vec3 col = mix(deep_red, hot_orange, smoothstep(0.05, 0.38, intensity));
    col = mix(col, bright_yel, smoothstep(0.35, 0.72, intensity * (1.15 - 0.55 * y)));
    col = mix(col, white_core, smoothstep(0.70, 0.96, intensity * (1.2 - 0.85 * y)));

    o_color = vec4(col * intensity * 1.15, 1.0);
}
)GLSL";

}  // namespace thps::whp_shaders
