// SPDX-License-Identifier: GPL-3.0-or-later
// Example Custom Shader: Warm Commodore 1084S CRT Monitor with phosphor halation & bezel
#version 330 core
in vec2 v_uv;
out vec4 frag_color;

uniform sampler2D u_tex;
uniform vec2  u_tex_size;
uniform vec2  u_out_size;
uniform float u_scanline;
uniform float u_curvature;
uniform float u_bloom;
uniform float u_mask;
uniform float u_time;
uniform int   u_vfx_lighting;
uniform vec2  u_shake;

vec2 curve_uv(vec2 uv, float amt) {
    vec2 c = uv * 2.0 - 1.0;
    c += c * (c.yx * c.yx) * amt;
    return c * 0.5 + 0.5;
}

void main() {
    vec2 uv = curve_uv(v_uv + u_shake, max(u_curvature, 0.06));
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        frag_color = vec4(0.01, 0.01, 0.015, 1.0);
        return;
    }

    vec2 px = 1.0 / u_tex_size;
    // Slight horizontal RGB phosphor convergence offset
    float r = texture(u_tex, uv + vec2( px.x * 0.45, 0.0)).r;
    float g = texture(u_tex, uv).g;
    float b = texture(u_tex, uv + vec2(-px.x * 0.45, 0.0)).b;
    vec3 col = vec3(r, g, b);

    // Warm 5-tap phosphor halation bloom
    vec3 halo = (
        texture(u_tex, uv + vec2( px.x * 2.0,  0.0)).rgb +
        texture(u_tex, uv + vec2(-px.x * 2.0,  0.0)).rgb +
        texture(u_tex, uv + vec2( 0.0,  px.y)).rgb +
        texture(u_tex, uv + vec2( 0.0, -px.y)).rgb
    ) * 0.25;
    col = mix(col, max(col, halo * 1.18), u_bloom * 0.65);

    if (u_vfx_lighting != 0) {
        float hot = max(0.0, (halo.r - halo.b) * 0.8 + max(halo.r, halo.g) - 0.52);
        col += halo * hot * 0.65;
    }

    // Smooth 200-line CRT scanlines with brightness-dependent beam bloom
    float scan = sin(uv.y * u_tex_size.y * 3.14159265);
    float lum = dot(col, vec3(0.299, 0.587, 0.114));
    col *= 1.0 - (u_scanline * mix(1.0, 0.42, lum)) * (1.0 - scan * scan);

    // Fine aperture grille
    float gx = mod(gl_FragCoord.x, 3.0);
    vec3 mask_rgb = (gx < 1.0) ? vec3(1.0, 1.0 - u_mask, 1.0 - u_mask)
                  : (gx < 2.0) ? vec3(1.0 - u_mask, 1.0, 1.0 - u_mask)
                               : vec3(1.0 - u_mask, 1.0 - u_mask, 1.0);
    col *= mask_rgb;

    // Rounded glass bezel vignette + warm 1084S white point
    vec2 edge = uv * (1.0 - uv.yx);
    float vig = clamp(pow(edge.x * edge.y * 20.0, 0.22), 0.0, 1.0);
    col *= mix(1.0, vig, 0.55) * vec3(1.05, 1.00, 0.94);

    frag_color = vec4(clamp(col, 0.0, 1.0), 1.0);
}
