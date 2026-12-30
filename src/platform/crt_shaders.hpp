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
inline constexpr const char* kCrtFragGlsl = R"GLSL(
#version 330 core
in vec2 v_uv;
out vec4 frag_color;

uniform sampler2D u_tex;
uniform vec2  u_tex_size;      // 640.0, 200.0
uniform vec2  u_out_size;      // viewport pixel size
uniform int   u_mode;
uniform float u_scanline;      // 0.0 .. 0.85
uniform float u_curvature;     // 0.0 .. 0.25
uniform float u_bloom;         // 0.0 .. 1.0
uniform float u_mask;          // 0.0 .. 0.5
uniform int   u_vfx_lighting;  // 0 or 1
uniform vec2  u_shake;         // screen shake UV offset

vec2 apply_curvature(vec2 uv, float amount) {
    vec2 c = uv * 2.0 - 1.0;
    vec2 offset = c.yx * c.yx * amount;
    c += c * offset;
    return c * 0.5 + 0.5;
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

    // Optional Dynamic Muzzle/Explosion Lighting VFX (amplifies warm bright fireballs)
    if (u_vfx_lighting != 0) {
        vec3 glow = sample_bloom(uv);
        float hot = max(0.0, (glow.r - glow.b) * 0.8 + max(glow.r, glow.g) - 0.55);
        col += glow * hot * 0.65;
    }

    if (u_mode == 0) {
        frag_color = vec4(col, 1.0);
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
