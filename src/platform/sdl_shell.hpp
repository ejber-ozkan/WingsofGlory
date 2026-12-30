// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace wof::platform {

enum class AspectMode : int {
    Original4x3 = 0,
    Widescreen16x9 = 1,
};

enum class CrtShaderMode : int {
    None = 0,
    CrtEasymode = 1,
    CrtLottes = 2,
    CrtGeom = 3,
};

enum class ControlMode : int {
    ClassicAmiga1Button = 0,
    ModernAssisted = 1,
};

struct RecompSettings {
    AspectMode aspect = AspectMode::Original4x3;
    int target_fps = 60; // 50 (PAL), 60 (NTSC), 120 (High Refresh)
    bool smooth_motion = true; // Sub-tick 50/60/120 FPS camera & sprite interpolation
    bool integer_scale = false;
    bool fullscreen = false;

    CrtShaderMode shader = CrtShaderMode::None;
    std::string custom_shader_file; // empty = use built-in preset; otherwise filename in shaders/
    float scanline_strength = 0.35f;
    float crt_curvature = 0.08f;
    float crt_bloom = 0.45f;
    float crt_mask = 0.18f;

    bool vfx_enhanced_explosions = false;
    bool vfx_screen_shake = false;
    bool vfx_dynamic_lighting = false;

    ControlMode controls = ControlMode::ClassicAmiga1Button;
    bool input_keyboard = true;
    bool input_mouse = true;
    bool input_gamepad = true;
    float stick_deadzone = 0.28f;
    bool assist_auto_takeoff = true;
    bool assist_auto_landing = true;
    bool assist_intuitive_pitch = true; // UP alone climbs; releasing DOWN auto-levels nose
    bool assist_island_slowdown = true;
    float island_slowdown_pace = 0.75f; // 0.50..1.00 tactical frame pace near enemy islands
    bool assist_carrier_landing = false;
    bool assist_torpedo_cue = false;

    // Cheats (wired directly to wings's built-in 1990 engine flags)
    bool cheat_indestructible = false;  // A4-16524 = 0xFFFF (immune to enemy fire; ground crashes still apply)
    bool cheat_infinite_ammo = false;   // A4-23697 = 0xFF (infinite bombs/rockets/torpedoes; MG already unlimited)
    bool cheat_infinite_fuel = false;   // A4-24440 = 0x80
    bool cheat_infinite_lives = false;  // A4-23714 >= 3
    bool cheat_unlock_colin = false;    // A4-20710 = 5 (unlock classic 1990 COLIN keyboard cheats)

    bool custom_image_overrides = false;
    bool skip_intro = false;
    float master_volume = 0.85f;
    bool audio_muted = false;
    std::string active_asset_label = "Verified Amiga Assets";
};

struct AmigaKeyEvent {
    uint8_t ie_class = 1; // 1 = IECLASS_RAWKEY, 2 = IECLASS_RAWMOUSE
    uint16_t ie_code = 0;
    int16_t ie_x = 0;
    int16_t ie_y = 0;
};

struct InputState {
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool fire = false;
    bool ordnance = false;
    bool trigger_auto_takeoff = false;
    bool trigger_auto_landing = false;
    bool mouse_left = false;
    bool quit = false;
    std::vector<AmigaKeyEvent> events;
};

class SdlShell {
public:
    SdlShell() = default;
    ~SdlShell();

    bool init(int width, int height);
    void shutdown();

    // First-run native SDL3 drag-and-drop disk importer (used if extracted assets are missing).
    // Returns true once a valid Amiga ADF/Disk.1 has been extracted to out_extract_root.
    static bool run_disk_drop_screen(const std::filesystem::path& out_extract_root);

    InputState poll_input();
    void present_rgba32(std::span<const uint32_t> pixels, int width, int height);
    void push_audio_stereo(const int16_t* samples_lr, int num_frames);
    void pace_frame(int override_fps = 0);

    RecompSettings& settings() { return settings_; }
    const RecompSettings& settings() const { return settings_; }
    bool menu_open() const { return show_menu_; }
    void set_menu_open(bool open) { show_menu_ = open; }
    void set_hud_banner(std::string text) { hud_banner_ = std::move(text); }
    void set_asset_paths(std::filesystem::path asset_root, std::filesystem::path override_root);
    bool consume_override_rescan_request();

    // One-shot cheat actions triggered from the Recomp Menu
    int  consume_cheat_switch_weapon(); // -1 = none, 0 = Bombs, 1 = Rockets, 2 = Torpedoes
    bool consume_cheat_refuel_repair();
    bool consume_cheat_add_life();

    static uint16_t encode_amiga_joydat(bool up, bool down, bool left, bool right);

private:
    void update_title();
    void draw_recomp_menu();
    void draw_hud_assists(float vx, float vy, float vw, float vh);
    void apply_authentic_preset();
    void apply_modern_preset();
    void open_asset_picker();
    bool init_gl_pipeline(int width, int height);
    void scan_custom_shaders();
    bool load_custom_shader(const std::filesystem::path& frag_path);
    void scan_overrides_summary();
    void load_settings();
    void save_settings() const;

    std::string settings_path_;
    std::filesystem::path asset_root_ = "extracted/Wings_of_Fury";
    std::filesystem::path override_root_ = "overrides";
    std::filesystem::path shaders_dir_ = "shaders";

    void* window_ = nullptr;
    void* gl_ctx_ = nullptr;
    std::vector<void*> gamepads_;
    void* audio_stream_ = nullptr;
    uint64_t last_frame_ns_ = 0;

    uint32_t gl_prog_ = 0;
    uint32_t custom_gl_prog_ = 0;
    uint32_t gl_vao_ = 0;
    uint32_t gl_tex_ = 0;
    std::vector<std::filesystem::path> custom_shader_files_;
    int custom_shader_idx_ = -1;
    std::string custom_shader_status_;
    std::string override_summary_ = "Not scanned";
    std::string export_status_;
    bool override_rescan_requested_ = false;
    int  cheat_switch_weapon_req_ = -1;
    bool cheat_refuel_repair_req_ = false;
    bool cheat_add_life_req_ = false;
    float shake_energy_ = 0.0f;
    float prev_hot_ratio_ = 0.0f;
    uint32_t frame_counter_ = 0;

    RecompSettings settings_;
    bool show_menu_ = true;
    std::string picked_asset_status_;
    std::string hud_banner_;
    std::string gamepad_summary_ = "None detected (connect Xbox / PS4 / PS5 / Switch pad)";
    int tex_w_ = 0;
    int tex_h_ = 0;
};

} // namespace wof::platform
