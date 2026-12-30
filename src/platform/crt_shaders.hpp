// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace wof::platform {

// Fullscreen quad vertex shader (OpenGL 3.3 Core, cross-platform Windows/macOS/Linux)
inline constexpr const char* kQuadVertGlsl = R"GLSL(
#version 330 core
out vec2 v_uv;
void main() {
    vec2 pos = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                    (gl_VertexID == 2) ? 3.0 : -1.0);
    v_uv = vec2((pos.x + 1.0) * 0.5, 1.0 - (pos.y + 1.0) * 0.5);
    gl_Position = vec4(pos, 0.0, 1.0);
}
)GLSL";

// Unified CRT & Modern VFX Fragment Shader supporting:
//   u_mode = 0 : Sharp Authentic 1990 (nearest pixels)
//   u_mode = 1 : CRT-Easymode (crisp scanlines + subtle aperture grille)
//   u_mode = 2 : CRT-Lottes (shadow mask + barrel curvature + phosphor bloom)
//   u_mode = 3 : CRT-Geom (warm curved Amiga monitor + halation + rounded corners)
// Plus optional Modern VFX layers (all toggleable independently in the Recomp Menu):
//   - Atmospheric Pacific Sky gradient, sunlit horizon, drifting cirrus wisps & ocean shimmer
//   - Real-time GPU 2D Point Lights (up to 8 live explosions, rockets & muzzle flashes) + ocean reflections
//   - Multi-ring wide fire/explosion bloom & hit-damage red edge flash
//   - Telemetry-driven damped screen shake
inline constexpr const char* kCrtFragGlsl = R"GLSL(
#version 330 core
in vec2 v_uv;
out vec4 frag_color;

uniform sampler2D u_tex;
uniform vec2  u_tex_size;       // 640.0, 200.0
uniform vec2  u_out_size;       // viewport pixel size
uniform int   u_mode;
uniform float u_scanline;       // 0.0 .. 0.85
uniform float u_curvature;      // 0.0 .. 0.25
uniform float u_bloom;          // 0.0 .. 1.0
uniform float u_mask;           // 0.0 .. 0.5
uniform float u_time;           // seconds
uniform int   u_in_gameplay;    // 1 during active flight/carrier mission, 0 on menus/intro
uniform int   u_vfx_lighting;   // 0 or 1 (dynamic point lights + wide fire bloom)
uniform int   u_vfx_atmosphere; // 0 or 1 (sunlit Pacific sky gradient + ocean shimmer)
uniform float u_vfx_intensity;  // 0.25 .. 1.50
uniform float u_cam_x;          // live world camera X for parallax sky/sun/water
uniform float u_cam_y;          // live world camera Y for altitude sky deepening
uniform float u_damage_flash;   // 0.0 .. 1.0 red damage edge flash
uniform vec2  u_shake;          // screen shake UV offset
uniform int   u_light_count;    // 0 .. 8
uniform vec4  u_light_pos[8];   // (uv.x, uv.y, radius, intensity)
uniform vec3  u_light_col[8];   // RGB light tint

vec2 apply_curvature(vec2 uv, float amount) {
    vec2 c = uv * 2.0 - 1.0;
    vec2 offset = c.yx * c.yx * amount;
    c += c * offset;
    return c * 0.5 + 0.5;
}

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float vnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float fbm3(vec2 p) {
    float v = 0.0;
    float a = 0.55;
    for (int i = 0; i < 3; ++i) {
        v += a * vnoise(p);
        p = p * 2.07 + vec2(13.1, 7.7);
        a *= 0.48;
    }
    return v;
}

vec3 sample_bloom(vec2 uv) {
    vec2 px = vec2(1.0 / u_tex_size.x, 1.0 / u_tex_size.y);
    vec3 sum = vec3(0.0);
    sum += texture(u_tex, uv + vec2(-px.x * 2.0, 0.0)).rgb * 0.15;
    sum += texture(u_tex, uv + vec2( px.x * 2.0, 0.0)).rgb * 0.15;
    sum += texture(u_tex, uv + vec2(0.0, -px.y)).rgb * 0.20;
    sum += texture(u_tex, uv + vec2(0.0,  px.y)).rgb * 0.20;
    sum += texture(u_tex, uv + vec2(-px.x, -px.y)).rgb * 0.075;
    sum += texture(u_tex, uv + vec2( px.x, -px.y)).rgb * 0.075;
    sum += texture(u_tex, uv + vec2(-px.x,  px.y)).rgb * 0.075;
    sum += texture(u_tex, uv + vec2( px.x,  px.y)).rgb * 0.075;
    return sum;
}

// Wide multi-ring bloom isolating warm fire, explosions, and tracers (playfield only)
vec3 sample_fire_bloom(vec2 uv) {
    vec2 px = vec2(1.0 / 320.0, 1.0 / 200.0);
    vec3 acc = vec3(0.0);
    const vec2 dirs[8] = vec2[8](
        vec2( 1.0,  0.0), vec2(-1.0,  0.0), vec2(0.0,  1.0), vec2( 0.0, -1.0),
        vec2( 0.71, 0.71), vec2(-0.71, 0.71), vec2(0.71, -0.71), vec2(-0.71, -0.71)
    );
    for (int r = 0; r < 3; ++r) {
        float rad = (r == 0) ? 2.5 : ((r == 1) ? 6.0 : 12.0);
        float wt  = (r == 0) ? 0.55 : ((r == 1) ? 0.30 : 0.15);
        for (int i = 0; i < 8; ++i) {
            vec2 suv = uv + dirs[i] * px * rad;
            if (suv.y >= 0.810 || suv.y < 0.0 || suv.x < 0.0 || suv.x > 1.0) continue;
            vec3 c = texture(u_tex, suv).rgb;
            // Isolate bright incandescent yellow-orange fireballs (excludes red flag stripes & dark orange accents)
            float fire_w = smoothstep(0.84, 0.98, c.r)
                         * smoothstep(0.46, 0.85, c.g)
                         * smoothstep(0.42, 0.14, c.b);
            acc += c * fire_w * (wt / 8.0);
        }
    }
    return acc;
}

void main() {
    vec2 uv = v_uv + u_shake;

    float curv = (u_mode == 2 || u_mode == 3) ? u_curvature : 0.0;
    if (curv > 0.001) {
        uv = apply_curvature(uv, curv);
    }

    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        frag_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec3 col = texture(u_tex, uv).rgb;
    bool in_playfield = (u_in_gameplay != 0 && uv.y < 0.810);
    float inten = clamp(u_vfx_intensity, 0.25, 1.50);

    // 1. Atmospheric Pacific Sky & Shimmering Ocean VFX (strictly playfield only)
    bool is_ocean = false;
    float sky_dist = length(col - vec3(0.0, 0.6667, 1.0));
    if (in_playfield && u_vfx_atmosphere != 0) {
        // Exact Amiga $0AF sky blue: RGB(0, 170, 255) = vec3(0.0, 0.6667, 1.0)
        float sun_x = fract(0.76 - u_cam_x * 0.000018);
        float alt_t = clamp((u_cam_y - 150.0) / 420.0, 0.0, 1.0);
        vec2 sun_pos = vec2(sun_x, clamp(0.22 + alt_t * 0.14, 0.15, 0.45));

        if (sky_dist < 0.045) {
            float t = clamp(uv.y / 0.76, 0.0, 1.0);
            vec3 zenith  = mix(vec3(0.04, 0.28, 0.72), vec3(0.01, 0.11, 0.40), alt_t);
            vec3 mid_sky = mix(vec3(0.16, 0.62, 0.96), vec3(0.06, 0.36, 0.78), alt_t);
            vec3 horizon = mix(vec3(0.74, 0.90, 0.99), vec3(0.28, 0.62, 0.92), alt_t);
            vec3 sky = mix(zenith, mid_sky, smoothstep(0.0, 0.55, t));
            sky = mix(sky, horizon, smoothstep(0.48, 1.0, t));

            // Warm golden Pacific sun & atmospheric scattering halo + subtle horizon glow
            vec2 d_sun = (uv - sun_pos) * vec2(1.6, 1.0);
            float s_dist = length(d_sun);
            float sun_disc = smoothstep(0.058, 0.022, s_dist);
            float sun_halo = exp(-s_dist * 4.2) * 0.52 + exp(-s_dist * 1.6) * 0.20;
            sky += vec3(1.0, 0.90, 0.65) * sun_halo;
            sky = mix(sky, vec3(1.0, 0.98, 0.88), sun_disc * 0.94);

            // Soft layered high-altitude parallax cirrus wisps
            vec2 c_uv = vec2(uv.x * 4.2 + u_cam_x * 0.00035 + u_time * 0.008, uv.y * 6.2);
            float wisp = smoothstep(0.50, 0.82, fbm3(c_uv)) * smoothstep(0.76, 0.18, uv.y);
            sky = mix(sky, vec3(0.97, 0.98, 1.0), wisp * 0.40);

            // Warm sunlit mist band right near the Pacific horizon
            float haze = smoothstep(0.55, 0.79, uv.y) * 0.28 * (1.0 - alt_t * 0.75);
            sky = mix(sky, vec3(0.94, 0.96, 0.99), haze);

            col = mix(col, sky, clamp(0.92 * inten, 0.0, 1.0));
        } else if (uv.y > 0.73 && col.b > col.r + 0.18 && col.r < 0.32) {
            is_ocean = true;
            // Crisp horizontal Pacific sunlight glitter path & subtle ocean depth sheen
            float wx = uv.x * 95.0 + u_cam_x * 0.14;
            float wy = (uv.y - 0.74) * 320.0;
            float crest = 0.5 + 0.5 * sin(wy + u_time * 3.8 + sin(wx * 0.25) * 1.6);
            float sparkle_n = vnoise(vec2(wx * 0.85 + u_time * 2.4, wy * 0.95 - u_time * 1.5));
            float sparkle = smoothstep(0.64, 0.94, sparkle_n) * smoothstep(0.45, 0.95, crest);
            float sun_col = exp(-abs(uv.x - sun_pos.x) * 5.2);
            float depth_t = clamp((uv.y - 0.755) / 0.055, 0.0, 1.0);
            vec3 water_tint = mix(vec3(0.06, 0.24, 0.36), vec3(-0.04, -0.02, 0.05), depth_t);
            vec3 water_sheen = water_tint * 0.35
                             + vec3(1.0, 0.95, 0.78) * sparkle * (0.12 + 0.78 * sun_col);
            col += water_sheen * inten;
        }
    } else if (in_playfield && sky_dist >= 0.05 && uv.y > 0.73 && col.b > col.r + 0.18 && col.r < 0.32) {
        is_ocean = true;
    }

    // 2. Dynamic Explosion & Muzzle Point Lighting + Wide Fire Bloom (playfield only)
    if (in_playfield && u_vfx_lighting != 0) {
        // Wide multi-ring fire glow
        vec3 fbloom = sample_fire_bloom(uv);
        col += fbloom * (1.35 * inten);

        // Up to 8 live 2D point lights from real explosions, rockets, and Hellcat muzzle
        vec3 light_add = vec3(0.0);
        for (int i = 0; i < 8; ++i) {
            if (i >= u_light_count) break;
            vec4 lp = u_light_pos[i]; // (u, v, radius, intensity)
            vec2 delta = (uv - lp.xy) * vec2(1.6, 1.0);
            float dist = length(delta);
            float att = clamp(1.0 - dist / max(lp.z, 0.001), 0.0, 1.0);
            att = att * att;
            light_add += u_light_col[i] * (att * lp.w);

            // Shimmering firelight reflection on Pacific Ocean water directly beneath blasts!
            if (is_ocean && lp.y < 0.78) {
                float dx = abs(uv.x - lp.x);
                float r_wave = 0.55 + 0.45 * sin(uv.x * 70.0 + u_time * 9.0 + uv.y * 55.0);
                float refl = exp(-dx * (11.0 / max(lp.z, 0.08))) * r_wave * lp.w * 0.65;
                light_add += u_light_col[i] * refl;
            }
        }
        // Screen-like additive lighting that brightens dark hulls/islands without washing out white
        col += light_add * (0.65 + 0.55 * (1.0 - col)) * inten;
    }

    // 3. Subtle peripheral red edge flash when taking battle damage (oil hit)
    if (in_playfield && u_damage_flash > 0.01) {
        vec2 ec = (uv - vec2(0.5, 0.405)) * vec2(2.0, 2.47);
        float edge = smoothstep(0.62, 1.30, length(ec));
        col = mix(col, vec3(0.95, 0.10, 0.04), edge * u_damage_flash * 0.52);
    }

    if (u_mode == 0) {
        frag_color = vec4(clamp(col, 0.0, 1.0), 1.0);
        return;
    }

    // Phosphor bloom for CRT-Lottes (2) and CRT-Geom (3)
    if (u_mode >= 2 && u_bloom > 0.001) {
        vec3 b = sample_bloom(uv);
        col = mix(col, max(col, b * 1.15), u_bloom * 0.55);
    }

    // Scanline beam profile (200 Amiga scanlines)
    float scan_phase = uv.y * u_tex_size.y * 3.14159265;
    float beam = sin(scan_phase);
    beam = beam * beam;
    float lum = dot(col, vec3(0.299, 0.587, 0.114));
    // Brighter pixels widen the CRT electron beam (authentic Lottes/Geom behavior)
    float eff_scan = u_scanline * mix(1.0, 0.45, lum);
    col *= 1.0 - eff_scan * (1.0 - beam);

    // Shadow mask / aperture grille
    if (u_mask > 0.001) {
        float gx = mod(gl_FragCoord.x, 3.0);
        vec3 mask_rgb = (gx < 1.0) ? vec3(1.0, 1.0 - u_mask, 1.0 - u_mask)
                      : (gx < 2.0) ? vec3(1.0 - u_mask, 1.0, 1.0 - u_mask)
                                   : vec3(1.0 - u_mask, 1.0 - u_mask, 1.0);
        col *= mask_rgb;
    }

    // Subtle CRT bezel vignette for Lottes & Geom
    if (u_mode >= 2) {
        vec2 vig = uv * (1.0 - uv.yx);
        float v = clamp(pow(vig.x * vig.y * 18.0, 0.18), 0.0, 1.0);
        col *= mix(1.0, v, 0.45);
        if (u_mode == 3) {
            // Warm Amiga 1084S phosphor tint
            col *= vec3(1.03, 1.00, 0.96);
        }
    }

    frag_color = vec4(clamp(col, 0.0, 1.0), 1.0);
}
)GLSL";

} // namespace wof::platform
