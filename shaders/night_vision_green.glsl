// SPDX-License-Identifier: GPL-3.0-or-later
// Example Custom Shader: Retro P39 Green Phosphor Radar / Monochrome CRT
#version 330 core
in vec2 v_uv;
out vec4 frag_color;

uniform sampler2D u_tex;
uniform vec2  u_tex_size;
uniform float u_scanline;
uniform float u_curvature;
uniform float u_bloom;
uniform float u_time;
uniform vec2  u_shake;

void main() {
    vec2 uv = v_uv + u_shake;
    if (u_curvature > 0.001) {
        vec2 c = uv * 2.0 - 1.0;
        c += c * (c.yx * c.yx) * u_curvature;
        uv = c * 0.5 + 0.5;
    }
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        frag_color = vec4(0.0, 0.02, 0.0, 1.0);
        return;
    }

    vec3 src = texture(u_tex, uv).rgb;
    float lum = dot(src, vec3(0.299, 0.587, 0.114));

    vec2 px = 1.0 / u_tex_size;
    float glow = (
        dot(texture(u_tex, uv + vec2( px.x * 2.0, 0.0)).rgb, vec3(0.3, 0.6, 0.1)) +
        dot(texture(u_tex, uv + vec2(-px.x * 2.0, 0.0)).rgb, vec3(0.3, 0.6, 0.1)) +
        dot(texture(u_tex, uv + vec2(0.0,  px.y)).rgb, vec3(0.3, 0.6, 0.1)) +
        dot(texture(u_tex, uv + vec2(0.0, -px.y)).rgb, vec3(0.3, 0.6, 0.1))
    ) * 0.25;
    lum = mix(lum, max(lum, glow * 1.2), max(u_bloom, 0.35) * 0.6);

    float scan = sin(uv.y * u_tex_size.y * 3.14159265);
    lum *= 1.0 - max(u_scanline, 0.25) * (1.0 - scan * scan);

    // Subtle rolling CRT sync hum bar
    float hum = 0.97 + 0.03 * sin(uv.y * 8.0 - u_time * 3.0);
    vec3 phosphor = vec3(0.16, 1.00, 0.32) * (lum * hum) + vec3(0.0, 0.025, 0.005);

    vec2 vig = uv * (1.0 - uv.yx);
    phosphor *= mix(1.0, clamp(pow(vig.x * vig.y * 16.0, 0.20), 0.0, 1.0), 0.45);
    frag_color = vec4(clamp(phosphor, 0.0, 1.0), 1.0);
}
