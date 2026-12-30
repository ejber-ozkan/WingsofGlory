# WingsofGlory (a Wings of Fury Recomp) — Custom GLSL Shaders (`shaders/`)

Drop any OpenGL 3.3 Core (`#version 330 core`) fragment shader (`*.glsl` or `*.frag`) into this folder and click **Reload** in the Recomp Menu (`F1` / `Tab`) -> **GPU CRT Shaders** to load it live.

## Available Inputs & Uniforms

```glsl
#version 330 core
in vec2 v_uv;                  // Normalized screen UV (0..1, top-to-bottom)
out vec4 frag_color;

uniform sampler2D u_tex;       // 640x200 Amiga framebuffer RGBA8
uniform vec2  u_tex_size;      // vec2(640.0, 200.0)
uniform vec2  u_out_size;      // Current viewport size in pixels
uniform int   u_mode;          // Built-in preset index
uniform float u_scanline;      // Recomp Menu Scanline Strength (0.0..0.85)
uniform float u_curvature;     // Recomp Menu CRT Curvature (0.0..0.20)
uniform float u_bloom;         // Recomp Menu Phosphor Bloom (0.0..1.0)
uniform float u_mask;          // Recomp Menu Shadow Mask (0.0..0.45)
uniform float u_time;          // Seconds since launch
uniform int   u_vfx_lighting;  // Dynamic Explosion Lighting toggle (0 or 1)
uniform vec2  u_shake;         // Screen shake UV offset
```

## Included Free GPL-3.0 Examples
- `amiga_1084s_warm.glsl` — Warm Commodore 1084S CRT monitor look with phosphor halation, scanlines, and rounded glass bezel.
- `night_vision_green.glsl` — Classic monochrome P39 green radar/CRT phosphor display.

You can also adapt any free public CRT/post-processing shaders (such as those from [libretro/slang-shaders](https://github.com/libretro/slang-shaders/tree/master/crt)) to use the uniforms above.
