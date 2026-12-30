// SPDX-License-Identifier: GPL-3.0-or-later
#include "platform/sdl_shell.hpp"
#include "platform/crt_shaders.hpp"
#include "assets/adf_reader.hpp"
#include "assets/asset_exporter.hpp"
#include "assets/checksums.hpp"
#include "assets/override_loader.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace wof::platform {

namespace {

// Minimal cross-platform OpenGL 3.3 Core function pointers loaded via SDL_GL_GetProcAddress
using PFN_glCreateShader        = GLuint (APIENTRY*)(GLenum);
using PFN_glShaderSource        = void   (APIENTRY*)(GLuint, GLsizei, const GLchar* const*, const GLint*);
using PFN_glCompileShader       = void   (APIENTRY*)(GLuint);
using PFN_glGetShaderiv         = void   (APIENTRY*)(GLuint, GLenum, GLint*);
using PFN_glGetShaderInfoLog    = void   (APIENTRY*)(GLuint, GLsizei, GLsizei*, GLchar*);
using PFN_glCreateProgram       = GLuint (APIENTRY*)();
using PFN_glAttachShader        = void   (APIENTRY*)(GLuint, GLuint);
using PFN_glLinkProgram         = void   (APIENTRY*)(GLuint);
using PFN_glGetProgramiv        = void   (APIENTRY*)(GLuint, GLenum, GLint*);
using PFN_glGetProgramInfoLog   = void   (APIENTRY*)(GLuint, GLsizei, GLsizei*, GLchar*);
using PFN_glDeleteShader        = void   (APIENTRY*)(GLuint);
using PFN_glDeleteProgram       = void   (APIENTRY*)(GLuint);
using PFN_glUseProgram          = void   (APIENTRY*)(GLuint);
using PFN_glGetUniformLocation  = GLint  (APIENTRY*)(GLuint, const GLchar*);
using PFN_glUniform1i           = void   (APIENTRY*)(GLint, GLint);
using PFN_glUniform1f           = void   (APIENTRY*)(GLint, GLfloat);
using PFN_glUniform2f           = void   (APIENTRY*)(GLint, GLfloat, GLfloat);
using PFN_glGenVertexArrays     = void   (APIENTRY*)(GLsizei, GLuint*);
using PFN_glBindVertexArray     = void   (APIENTRY*)(GLuint);
using PFN_glDeleteVertexArrays  = void   (APIENTRY*)(GLsizei, const GLuint*);
using PFN_glActiveTexture       = void   (APIENTRY*)(GLenum);

struct GlApi {
    PFN_glCreateShader       CreateShader = nullptr;
    PFN_glShaderSource       ShaderSource = nullptr;
    PFN_glCompileShader      CompileShader = nullptr;
    PFN_glGetShaderiv        GetShaderiv = nullptr;
    PFN_glGetShaderInfoLog   GetShaderInfoLog = nullptr;
    PFN_glCreateProgram      CreateProgram = nullptr;
    PFN_glAttachShader       AttachShader = nullptr;
    PFN_glLinkProgram        LinkProgram = nullptr;
    PFN_glGetProgramiv       GetProgramiv = nullptr;
    PFN_glGetProgramInfoLog  GetProgramInfoLog = nullptr;
    PFN_glDeleteShader       DeleteShader = nullptr;
    PFN_glDeleteProgram      DeleteProgram = nullptr;
    PFN_glUseProgram         UseProgram = nullptr;
    PFN_glGetUniformLocation GetUniformLocation = nullptr;
    PFN_glUniform1i          Uniform1i = nullptr;
    PFN_glUniform1f          Uniform1f = nullptr;
    PFN_glUniform2f          Uniform2f = nullptr;
    PFN_glGenVertexArrays    GenVertexArrays = nullptr;
    PFN_glBindVertexArray    BindVertexArray = nullptr;
    PFN_glDeleteVertexArrays DeleteVertexArrays = nullptr;
    PFN_glActiveTexture      ActiveTexture = nullptr;

    bool load() {
        auto get = [](const char* n) { return SDL_GL_GetProcAddress(n); };
        CreateShader       = reinterpret_cast<PFN_glCreateShader>(get("glCreateShader"));
        ShaderSource       = reinterpret_cast<PFN_glShaderSource>(get("glShaderSource"));
        CompileShader      = reinterpret_cast<PFN_glCompileShader>(get("glCompileShader"));
        GetShaderiv        = reinterpret_cast<PFN_glGetShaderiv>(get("glGetShaderiv"));
        GetShaderInfoLog   = reinterpret_cast<PFN_glGetShaderInfoLog>(get("glGetShaderInfoLog"));
        CreateProgram      = reinterpret_cast<PFN_glCreateProgram>(get("glCreateProgram"));
        AttachShader       = reinterpret_cast<PFN_glAttachShader>(get("glAttachShader"));
        LinkProgram        = reinterpret_cast<PFN_glLinkProgram>(get("glLinkProgram"));
        GetProgramiv       = reinterpret_cast<PFN_glGetProgramiv>(get("glGetProgramiv"));
        GetProgramInfoLog  = reinterpret_cast<PFN_glGetProgramInfoLog>(get("glGetProgramInfoLog"));
        DeleteShader       = reinterpret_cast<PFN_glDeleteShader>(get("glDeleteShader"));
        DeleteProgram      = reinterpret_cast<PFN_glDeleteProgram>(get("glDeleteProgram"));
        UseProgram         = reinterpret_cast<PFN_glUseProgram>(get("glUseProgram"));
        GetUniformLocation = reinterpret_cast<PFN_glGetUniformLocation>(get("glGetUniformLocation"));
        Uniform1i          = reinterpret_cast<PFN_glUniform1i>(get("glUniform1i"));
        Uniform1f          = reinterpret_cast<PFN_glUniform1f>(get("glUniform1f"));
        Uniform2f          = reinterpret_cast<PFN_glUniform2f>(get("glUniform2f"));
        GenVertexArrays    = reinterpret_cast<PFN_glGenVertexArrays>(get("glGenVertexArrays"));
        BindVertexArray    = reinterpret_cast<PFN_glBindVertexArray>(get("glBindVertexArray"));
        DeleteVertexArrays = reinterpret_cast<PFN_glDeleteVertexArrays>(get("glDeleteVertexArrays"));
        ActiveTexture      = reinterpret_cast<PFN_glActiveTexture>(get("glActiveTexture"));
        return CreateShader && CreateProgram && UseProgram && GenVertexArrays && ActiveTexture;
    }
} g_gl;

void SDLCALL on_asset_file_chosen(void* userdata, const char* const* filelist, int /*filter*/) {
    auto* status = static_cast<std::string*>(userdata);
    if (!filelist || !filelist[0]) {
        *status = "Selection cancelled.";
        return;
    }
    *status = std::string("Selected: ") + filelist[0] + " (run Launch_WingsOfFury or scripts/setup to re-lift)";
}

struct DropPickerState {
    std::string pending_path;
};

void SDLCALL on_drop_file_chosen(void* userdata, const char* const* filelist, int /*filter*/) {
    auto* st = static_cast<DropPickerState*>(userdata);
    if (filelist && filelist[0]) {
        st->pending_path = filelist[0];
    }
}

} // namespace

bool SdlShell::run_disk_drop_screen(const std::filesystem::path& out_extract_root) {
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    auto* win = SDL_CreateWindow("Wings of Fury: Static Recomp v0.1", 920, 520,
                                 SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (!win) { SDL_Quit(); return false; }
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) { SDL_DestroyWindow(win); SDL_Quit(); return false; }
    SDL_GL_MakeCurrent(win, ctx);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplSDL3_InitForOpenGL(win, ctx);
    ImGui_ImplOpenGL3_Init("#version 330 core");

    DropPickerState picker;
    std::string status_msg = "Drop your Wings of Fury .adf or WHDLoad Disk.1 onto this window, or click Choose files.";
    bool extracted_ok = false;
    bool running = true;

    auto try_extract = [&](const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary | std::ios::ate);
        if (!in) {
            status_msg = "Cannot open file: " + p.string();
            return;
        }
        const auto sz = in.tellg();
        if (sz <= 0) {
            status_msg = "Empty file: " + p.string();
            return;
        }
        std::vector<uint8_t> raw(static_cast<std::size_t>(sz));
        in.seekg(0);
        in.read(reinterpret_cast<char*>(raw.data()), sz);

        const auto ver = wof::assets::verify_buffer(raw);
        const auto adf = wof::assets::parse_adf(raw);
        if (!adf.ok) {
            status_msg = "Not a raw Amiga ADF/Disk.1 (" + adf.error + "). For .zip/.lha archives, use Launch_WingsOfFury.";
            return;
        }

        std::error_code ec;
        for (const auto& [rel, bytes] : adf.image.files) {
            const auto dst = out_extract_root / std::filesystem::path(rel);
            std::filesystem::create_directories(dst.parent_path(), ec);
            std::ofstream out(dst, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        status_msg = std::string(ver.matched ? "Verified & extracted: " : "Extracted (custom dump): ") + p.filename().string();
        extracted_ok = true;
        running = false;
    };

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.scancode == SDL_SCANCODE_ESCAPE) {
                running = false;
            } else if (ev.type == SDL_EVENT_DROP_FILE && ev.drop.data) {
                picker.pending_path = ev.drop.data;
            }
        }

        if (!picker.pending_path.empty()) {
            const std::filesystem::path p = picker.pending_path;
            picker.pending_path.clear();
            try_extract(p);
            if (!running) break;
        }

        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(win, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.043f, 0.067f, 0.125f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(static_cast<float>(w), static_cast<float>(h)));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.067f, 0.125f, 1.0f));
        ImGui::Begin("##disk_drop", nullptr,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

        ImGui::SetCursorPos(ImVec2(40.0f, 28.0f));
        ImGui::TextColored(ImVec4(0.49f, 0.95f, 0.83f, 1.0f), "|");
        ImGui::SameLine();
        ImGui::Text("WINGS OF FURY  /  AMIGA 1990");
        ImGui::SameLine(std::max(320.0f, static_cast<float>(w) - 220.0f));
        ImGui::TextColored(ImVec4(0.49f, 0.95f, 0.83f, 1.0f), "STATIC RECOMP v0.1");

        const float card_w = std::max(460.0f, static_cast<float>(w) - 80.0f);
        const float card_h = std::max(260.0f, static_cast<float>(h) - 140.0f);
        ImGui::SetCursorPos(ImVec2(40.0f, 76.0f));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.067f, 0.110f, 0.200f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.141f, 0.204f, 0.322f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
        ImGui::BeginChild("##drop_card", ImVec2(card_w, card_h), true);

        const char* title = "Drop your Amiga disk here";
        const float tw = ImGui::CalcTextSize(title).x;
        ImGui::SetCursorPos(ImVec2((card_w - tw) * 0.5f, card_h * 0.28f));
        ImGui::Text("%s", title);

        const char* sub = "Drag and drop your legally obtained .adf or WHDLoad Disk.1 onto this window.";
        const float sw = ImGui::CalcTextSize(sub).x;
        ImGui::SetCursorPos(ImVec2((card_w - sw) * 0.5f, card_h * 0.40f));
        ImGui::TextDisabled("%s", sub);

        const float bw = 260.0f, bh = 44.0f;
        ImGui::SetCursorPos(ImVec2((card_w - bw) * 0.5f, card_h * 0.54f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.486f, 0.953f, 0.831f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.608f, 0.976f, 0.878f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.027f, 0.125f, 0.149f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
        if (ImGui::Button("Choose Amiga Disk (.adf / Disk.1)", ImVec2(bw, bh))) {
            static const SDL_DialogFileFilter filters[] = {
                {"Amiga Disk Image", "adf;1"},
                {"All Files", "*"},
            };
            SDL_ShowOpenFileDialog(on_drop_file_chosen, &picker, win, filters, 2, nullptr, false);
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);

        ImGui::SetCursorPos(ImVec2(24.0f, card_h - 42.0f));
        ImGui::TextWrapped("%s", status_msg.c_str());

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);

        ImGui::SetCursorPos(ImVec2(40.0f, static_cast<float>(h) - 36.0f));
        ImGui::TextDisabled("Drag & Drop .adf / Disk.1   |   Esc  Exit   |   GNU GPL v3.0 (No copyrighted assets included)");

        ImGui::End();
        ImGui::PopStyleColor();

        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(win);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DestroyContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return extracted_ok;
}

SdlShell::~SdlShell() {
    shutdown();
}

bool SdlShell::init_gl_pipeline(int width, int height) {
    if (!g_gl.load()) return false;

    auto compile = [](GLenum type, const char* src) -> GLuint {
        GLuint sh = g_gl.CreateShader(type);
        g_gl.ShaderSource(sh, 1, &src, nullptr);
        g_gl.CompileShader(sh);
        GLint ok = 0;
        g_gl.GetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            g_gl.DeleteShader(sh);
            return 0;
        }
        return sh;
    };

    const GLuint vs = compile(GL_VERTEX_SHADER, kQuadVertGlsl);
    const GLuint fs = compile(GL_FRAGMENT_SHADER, kCrtFragGlsl);
    if (!vs || !fs) return false;

    gl_prog_ = g_gl.CreateProgram();
    g_gl.AttachShader(gl_prog_, vs);
    g_gl.AttachShader(gl_prog_, fs);
    g_gl.LinkProgram(gl_prog_);
    g_gl.DeleteShader(vs);
    g_gl.DeleteShader(fs);

    GLint linked = 0;
    g_gl.GetProgramiv(gl_prog_, GL_LINK_STATUS, &linked);
    if (!linked) return false;

    g_gl.GenVertexArrays(1, &gl_vao_);

    glGenTextures(1, &gl_tex_);
    glBindTexture(GL_TEXTURE_2D, gl_tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    return true;
}

bool SdlShell::init(int width, int height) {
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_XBOX, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_XBOX_ONE, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_SWITCH, "1");

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        return false;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    auto* win = SDL_CreateWindow(
        "Wings of Fury Recompiled (Amiga 1990) — F1: Recomp Menu | F2: 4:3/16:9",
        1280, 960,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE
    );
    if (!win) return false;

    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) {
        SDL_DestroyWindow(win);
        return false;
    }
    SDL_GL_MakeCurrent(win, ctx);
    SDL_GL_SetSwapInterval(1);

    if (!init_gl_pipeline(width, height)) {
        SDL_GL_DestroyContext(ctx);
        SDL_DestroyWindow(win);
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplSDL3_InitForOpenGL(win, ctx);
    ImGui_ImplOpenGL3_Init("#version 330 core");

    window_ = win;
    gl_ctx_ = ctx;
    tex_w_ = width;
    tex_h_ = height;

    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; ++i) {
            if (auto* pad = SDL_OpenGamepad(ids[i])) gamepads_.push_back(pad);
        }
        SDL_free(ids);
    }
    if (!gamepads_.empty()) {
        const char* name = SDL_GetGamepadName(static_cast<SDL_Gamepad*>(gamepads_[0]));
        gamepad_summary_ = name ? std::string(name) : "Connected Gamepad";
        if (gamepads_.size() > 1) {
            gamepad_summary_ += " (+" + std::to_string(gamepads_.size() - 1) + " more)";
        }
    }

    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16;
    spec.channels = 2;
    spec.freq = 44100;
    if (auto* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr)) {
        SDL_ResumeAudioStreamDevice(stream);
        audio_stream_ = stream;
    }
    last_frame_ns_ = SDL_GetTicksNS();

    if (char* pref = SDL_GetPrefPath("WingsOfFuryRecomp", "WingsOfFury")) {
        settings_path_ = std::string(pref) + "settings.ini";
        SDL_free(pref);
        load_settings();
        if (settings_.fullscreen) {
            SDL_SetWindowFullscreen(win, true);
        }
    }

    scan_custom_shaders();
    scan_overrides_summary();
    update_title();
    return true;
}

void SdlShell::set_asset_paths(std::filesystem::path asset_root, std::filesystem::path override_root) {
    asset_root_ = std::move(asset_root);
    override_root_ = std::move(override_root);
    scan_overrides_summary();
}

bool SdlShell::consume_override_rescan_request() {
    const bool r = override_rescan_requested_;
    override_rescan_requested_ = false;
    return r;
}

int SdlShell::consume_cheat_switch_weapon() {
    const int w = cheat_switch_weapon_req_;
    cheat_switch_weapon_req_ = -1;
    return w;
}

bool SdlShell::consume_cheat_refuel_repair() {
    const bool r = cheat_refuel_repair_req_;
    cheat_refuel_repair_req_ = false;
    return r;
}

bool SdlShell::consume_cheat_add_life() {
    const bool r = cheat_add_life_req_;
    cheat_add_life_req_ = false;
    return r;
}

void SdlShell::scan_overrides_summary() {
    const auto sc = wof::assets::count_overrides(override_root_);
    std::ostringstream oss;
    oss << sc.screen_pngs << " screen(s), " << sc.sprite_pngs << " sprite(s), " << sc.sound_wavs << " WAV(s)";
    override_summary_ = oss.str();
}

void SdlShell::scan_custom_shaders() {
    custom_shader_files_.clear();
    custom_shader_idx_ = -1;
    std::error_code ec;
    if (std::filesystem::is_directory(shaders_dir_, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(shaders_dir_, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext == ".glsl" || ext == ".frag") {
                custom_shader_files_.push_back(entry.path());
            }
        }
        std::sort(custom_shader_files_.begin(), custom_shader_files_.end());
    }

    if (!settings_.custom_shader_file.empty()) {
        for (std::size_t i = 0; i < custom_shader_files_.size(); ++i) {
            if (custom_shader_files_[i].filename().string() == settings_.custom_shader_file) {
                if (load_custom_shader(custom_shader_files_[i])) {
                    custom_shader_idx_ = static_cast<int>(i);
                }
                break;
            }
        }
    }
}

bool SdlShell::load_custom_shader(const std::filesystem::path& frag_path) {
    if (!gl_ctx_) return false;
    std::ifstream in(frag_path);
    if (!in) {
        custom_shader_status_ = "Cannot read shader: " + frag_path.string();
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string frag_src = ss.str();

    auto compile_with_log = [&](GLenum type, const char* src, std::string& err) -> GLuint {
        GLuint sh = g_gl.CreateShader(type);
        g_gl.ShaderSource(sh, 1, &src, nullptr);
        g_gl.CompileShader(sh);
        GLint ok = 0;
        g_gl.GetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[512] = {};
            if (g_gl.GetShaderInfoLog) g_gl.GetShaderInfoLog(sh, sizeof(log) - 1, nullptr, log);
            err = log;
            g_gl.DeleteShader(sh);
            return 0;
        }
        return sh;
    };

    std::string err;
    const GLuint vs = compile_with_log(GL_VERTEX_SHADER, kQuadVertGlsl, err);
    if (!vs) {
        custom_shader_status_ = "VS error: " + err;
        return false;
    }
    const GLuint fs = compile_with_log(GL_FRAGMENT_SHADER, frag_src.c_str(), err);
    if (!fs) {
        g_gl.DeleteShader(vs);
        custom_shader_status_ = "GLSL compile error: " + err;
        return false;
    }

    const GLuint prog = g_gl.CreateProgram();
    g_gl.AttachShader(prog, vs);
    g_gl.AttachShader(prog, fs);
    g_gl.LinkProgram(prog);
    g_gl.DeleteShader(vs);
    g_gl.DeleteShader(fs);

    GLint linked = 0;
    g_gl.GetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[512] = {};
        if (g_gl.GetProgramInfoLog) g_gl.GetProgramInfoLog(prog, sizeof(log) - 1, nullptr, log);
        g_gl.DeleteProgram(prog);
        custom_shader_status_ = std::string("GLSL link error: ") + log;
        return false;
    }

    if (custom_gl_prog_) g_gl.DeleteProgram(custom_gl_prog_);
    custom_gl_prog_ = prog;
    custom_shader_status_ = "Loaded custom shader: " + frag_path.filename().string();
    return true;
}

void SdlShell::load_settings() {
    if (settings_path_.empty()) return;
    std::ifstream in(settings_path_);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq);
        const std::string v = line.substr(eq + 1);
        try {
            if      (k == "aspect")                settings_.aspect = static_cast<AspectMode>(std::stoi(v));
            else if (k == "target_fps")            settings_.target_fps = std::stoi(v);
            else if (k == "smooth_motion")         settings_.smooth_motion = (std::stoi(v) != 0);
            else if (k == "integer_scale")         settings_.integer_scale = (std::stoi(v) != 0);
            else if (k == "fullscreen")            settings_.fullscreen = (std::stoi(v) != 0);
            else if (k == "shader")                settings_.shader = static_cast<CrtShaderMode>(std::stoi(v));
            else if (k == "custom_shader_file")    settings_.custom_shader_file = v;
            else if (k == "scanline_strength")     settings_.scanline_strength = std::stof(v);
            else if (k == "crt_curvature")         settings_.crt_curvature = std::stof(v);
            else if (k == "crt_bloom")             settings_.crt_bloom = std::stof(v);
            else if (k == "crt_mask")              settings_.crt_mask = std::stof(v);
            else if (k == "vfx_explosions")        settings_.vfx_enhanced_explosions = (std::stoi(v) != 0);
            else if (k == "vfx_shake")             settings_.vfx_screen_shake = (std::stoi(v) != 0);
            else if (k == "vfx_lighting")          settings_.vfx_dynamic_lighting = (std::stoi(v) != 0);
            else if (k == "controls")              settings_.controls = static_cast<ControlMode>(std::stoi(v));
            else if (k == "input_keyboard")        settings_.input_keyboard = (std::stoi(v) != 0);
            else if (k == "input_mouse")           settings_.input_mouse = (std::stoi(v) != 0);
            else if (k == "input_gamepad")         settings_.input_gamepad = (std::stoi(v) != 0);
            else if (k == "stick_deadzone")        settings_.stick_deadzone = std::stof(v);
            else if (k == "assist_auto_takeoff")   settings_.assist_auto_takeoff = (std::stoi(v) != 0);
            else if (k == "assist_auto_landing")   settings_.assist_auto_landing = (std::stoi(v) != 0);
            else if (k == "assist_intuitive_pitch")settings_.assist_intuitive_pitch = (std::stoi(v) != 0);
            else if (k == "assist_island_slowdown")settings_.assist_island_slowdown = (std::stoi(v) != 0);
            else if (k == "island_slowdown_pace")  settings_.island_slowdown_pace = std::clamp(std::stof(v), 0.50f, 1.0f);
            else if (k == "assist_carrier_landing")settings_.assist_carrier_landing = (std::stoi(v) != 0);
            else if (k == "assist_torpedo_cue")    settings_.assist_torpedo_cue = (std::stoi(v) != 0);
            else if (k == "cheat_indestructible")  settings_.cheat_indestructible = (std::stoi(v) != 0);
            else if (k == "cheat_infinite_ammo")   settings_.cheat_infinite_ammo = (std::stoi(v) != 0);
            else if (k == "cheat_infinite_fuel")   settings_.cheat_infinite_fuel = (std::stoi(v) != 0);
            else if (k == "cheat_infinite_lives")  settings_.cheat_infinite_lives = (std::stoi(v) != 0);
            else if (k == "cheat_unlock_colin")    settings_.cheat_unlock_colin = (std::stoi(v) != 0);
            else if (k == "custom_image_overrides")settings_.custom_image_overrides = (std::stoi(v) != 0);
            else if (k == "skip_intro")            settings_.skip_intro = (std::stoi(v) != 0);
            else if (k == "master_volume")         settings_.master_volume = std::stof(v);
            else if (k == "audio_muted")           settings_.audio_muted = (std::stoi(v) != 0);
        } catch (...) {}
    }
}

void SdlShell::save_settings() const {
    if (settings_path_.empty()) return;
    std::ofstream out(settings_path_);
    if (!out) return;
    out << "aspect=" << static_cast<int>(settings_.aspect) << "\n"
        << "target_fps=" << settings_.target_fps << "\n"
        << "smooth_motion=" << (settings_.smooth_motion ? 1 : 0) << "\n"
        << "integer_scale=" << (settings_.integer_scale ? 1 : 0) << "\n"
        << "fullscreen=" << (settings_.fullscreen ? 1 : 0) << "\n"
        << "shader=" << static_cast<int>(settings_.shader) << "\n"
        << "custom_shader_file=" << settings_.custom_shader_file << "\n"
        << "scanline_strength=" << settings_.scanline_strength << "\n"
        << "crt_curvature=" << settings_.crt_curvature << "\n"
        << "crt_bloom=" << settings_.crt_bloom << "\n"
        << "crt_mask=" << settings_.crt_mask << "\n"
        << "vfx_explosions=" << (settings_.vfx_enhanced_explosions ? 1 : 0) << "\n"
        << "vfx_shake=" << (settings_.vfx_screen_shake ? 1 : 0) << "\n"
        << "vfx_lighting=" << (settings_.vfx_dynamic_lighting ? 1 : 0) << "\n"
        << "controls=" << static_cast<int>(settings_.controls) << "\n"
        << "input_keyboard=" << (settings_.input_keyboard ? 1 : 0) << "\n"
        << "input_mouse=" << (settings_.input_mouse ? 1 : 0) << "\n"
        << "input_gamepad=" << (settings_.input_gamepad ? 1 : 0) << "\n"
        << "stick_deadzone=" << settings_.stick_deadzone << "\n"
        << "assist_auto_takeoff=" << (settings_.assist_auto_takeoff ? 1 : 0) << "\n"
        << "assist_auto_landing=" << (settings_.assist_auto_landing ? 1 : 0) << "\n"
        << "assist_intuitive_pitch=" << (settings_.assist_intuitive_pitch ? 1 : 0) << "\n"
        << "assist_island_slowdown=" << (settings_.assist_island_slowdown ? 1 : 0) << "\n"
        << "island_slowdown_pace=" << settings_.island_slowdown_pace << "\n"
        << "assist_carrier_landing=" << (settings_.assist_carrier_landing ? 1 : 0) << "\n"
        << "assist_torpedo_cue=" << (settings_.assist_torpedo_cue ? 1 : 0) << "\n"
        << "cheat_indestructible=" << (settings_.cheat_indestructible ? 1 : 0) << "\n"
        << "cheat_infinite_ammo=" << (settings_.cheat_infinite_ammo ? 1 : 0) << "\n"
        << "cheat_infinite_fuel=" << (settings_.cheat_infinite_fuel ? 1 : 0) << "\n"
        << "cheat_infinite_lives=" << (settings_.cheat_infinite_lives ? 1 : 0) << "\n"
        << "cheat_unlock_colin=" << (settings_.cheat_unlock_colin ? 1 : 0) << "\n"
        << "custom_image_overrides=" << (settings_.custom_image_overrides ? 1 : 0) << "\n"
        << "skip_intro=" << (settings_.skip_intro ? 1 : 0) << "\n"
        << "master_volume=" << settings_.master_volume << "\n"
        << "audio_muted=" << (settings_.audio_muted ? 1 : 0) << "\n";
}

void SdlShell::shutdown() {
    save_settings();
    if (audio_stream_) { SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(audio_stream_)); audio_stream_ = nullptr; }
    if (gl_ctx_) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        if (gl_tex_) { glDeleteTextures(1, &gl_tex_); gl_tex_ = 0; }
        if (gl_vao_) { g_gl.DeleteVertexArrays(1, &gl_vao_); gl_vao_ = 0; }
        if (custom_gl_prog_) { g_gl.DeleteProgram(custom_gl_prog_); custom_gl_prog_ = 0; }
        if (gl_prog_) { g_gl.DeleteProgram(gl_prog_); gl_prog_ = 0; }
        SDL_GL_DestroyContext(static_cast<SDL_GLContext>(gl_ctx_));
        gl_ctx_ = nullptr;
    }
    for (void* p : gamepads_) {
        if (p) SDL_CloseGamepad(static_cast<SDL_Gamepad*>(p));
    }
    gamepads_.clear();
    if (window_) { SDL_DestroyWindow(static_cast<SDL_Window*>(window_)); window_ = nullptr; }
    SDL_Quit();
}

void SdlShell::update_title() {
    if (!window_) return;
    const char* mode = (settings_.aspect == AspectMode::Original4x3) ? "4:3 Authentic" : "16:9 Widescreen";
    std::string title = std::string("Wings of Fury Recompiled (Amiga 1990) [") + mode +
                        "] — F1/Tab: Recomp Menu | F2: Aspect | F11: Fullscreen";
    SDL_SetWindowTitle(static_cast<SDL_Window*>(window_), title.c_str());
}

void SdlShell::apply_authentic_preset() {
    settings_.aspect = AspectMode::Original4x3;
    settings_.target_fps = 50;
    settings_.smooth_motion = false;
    settings_.shader = CrtShaderMode::None;
    settings_.custom_shader_file.clear();
    custom_shader_idx_ = -1;
    settings_.vfx_enhanced_explosions = false;
    settings_.vfx_screen_shake = false;
    settings_.vfx_dynamic_lighting = false;
    settings_.controls = ControlMode::ClassicAmiga1Button;
    settings_.assist_auto_takeoff = false;
    settings_.assist_auto_landing = false;
    settings_.assist_intuitive_pitch = false;
    settings_.assist_island_slowdown = false;
    settings_.assist_carrier_landing = false;
    settings_.assist_torpedo_cue = false;
    settings_.cheat_indestructible = false;
    settings_.cheat_infinite_ammo = false;
    settings_.cheat_infinite_fuel = false;
    settings_.cheat_infinite_lives = false;
    settings_.cheat_unlock_colin = false;
    settings_.custom_image_overrides = false;
    update_title();
}

void SdlShell::apply_modern_preset() {
    settings_.aspect = AspectMode::Widescreen16x9;
    settings_.target_fps = 60;
    settings_.smooth_motion = true;
    settings_.shader = CrtShaderMode::CrtLottes;
    settings_.scanline_strength = 0.35f;
    settings_.crt_curvature = 0.08f;
    settings_.crt_bloom = 0.50f;
    settings_.crt_mask = 0.18f;
    settings_.vfx_enhanced_explosions = true;
    settings_.vfx_screen_shake = true;
    settings_.vfx_dynamic_lighting = true;
    settings_.controls = ControlMode::ModernAssisted;
    settings_.assist_auto_takeoff = true;
    settings_.assist_auto_landing = true;
    settings_.assist_intuitive_pitch = true;
    settings_.assist_island_slowdown = true;
    settings_.island_slowdown_pace = 0.75f;
    settings_.assist_carrier_landing = true;
    settings_.assist_torpedo_cue = true;
    update_title();
}

void SdlShell::open_asset_picker() {
    static const SDL_DialogFileFilter filters[] = {
        {"Amiga Disk / Archive", "adf;zip;lha;1"},
        {"All Files", "*"},
    };
    SDL_ShowOpenFileDialog(
        on_asset_file_chosen,
        &picked_asset_status_,
        static_cast<SDL_Window*>(window_),
        filters, 2,
        nullptr, false
    );
}

void SdlShell::draw_hud_assists(float vx, float vy, float vw, float vh) {
    if (!settings_.assist_carrier_landing && !settings_.assist_torpedo_cue) return;
    auto* dl = ImGui::GetBackgroundDrawList();
    const float play_h = vh * (163.0f / 200.0f);

    if (settings_.assist_torpedo_cue) {
        // Optimal torpedo release band just above ocean line (y ~ 72%..80% of playfield)
        const float y_top = vy + play_h * 0.72f;
        const float y_bot = vy + play_h * 0.80f;
        dl->AddRectFilled(ImVec2(vx, y_top), ImVec2(vx + vw, y_bot), IM_COL32(40, 220, 120, 28));
        dl->AddLine(ImVec2(vx, y_top), ImVec2(vx + vw, y_top), IM_COL32(80, 255, 140, 110), 1.5f);
        dl->AddLine(ImVec2(vx, y_bot), ImVec2(vx + vw, y_bot), IM_COL32(80, 255, 140, 110), 1.5f);
        dl->AddText(ImVec2(vx + 12.0f, y_top + 2.0f), IM_COL32(120, 255, 160, 200), "TORPEDO DROP ZONE (LEVEL FLIGHT)");
    }

    if (settings_.assist_carrier_landing) {
        // Visual carrier landing glide-slope guide on lower-right approach path
        const float deck_y = vy + play_h * 0.76f;
        const float x0 = vx + vw * 0.58f;
        const float x1 = vx + vw * 0.96f;
        const float y1 = vy + play_h * 0.45f;
        dl->AddLine(ImVec2(x0, deck_y), ImVec2(x1, y1), IM_COL32(255, 220, 60, 160), 2.0f);
        dl->AddCircle(ImVec2(x0, deck_y), 8.0f, IM_COL32(255, 220, 60, 200), 16, 2.0f);
        dl->AddText(ImVec2(x0 - 45.0f, deck_y - 20.0f), IM_COL32(255, 230, 90, 210), "FLARE UP (HOOK)");
    }
}

void SdlShell::draw_recomp_menu() {
    ImGui::SetNextWindowSize(ImVec2(450, 560), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(24, 24), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("Wings of Fury - Recomp Menu (F1 / Tab to toggle)", &show_menu_)) {
        ImGui::TextDisabled("GPL-3.0 Static C++20 Recompilation (OpenGL 3.3 + SDL3)");
        ImGui::Separator();

        if (ImGui::Button("Authentic 1990 Preset")) apply_authentic_preset();
        ImGui::SameLine();
        if (ImGui::Button("Modern Enhanced Preset")) apply_modern_preset();

        ImGui::Spacing();
        if (ImGui::CollapsingHeader("Display & Aspect Ratio", ImGuiTreeNodeFlags_DefaultOpen)) {
            int aspect = static_cast<int>(settings_.aspect);
            if (ImGui::RadioButton("Amiga Original 4:3", &aspect, 0)) {
                settings_.aspect = AspectMode::Original4x3;
                update_title();
            }
            ImGui::SameLine();
            if (ImGui::RadioButton("Widescreen 16:9", &aspect, 1)) {
                settings_.aspect = AspectMode::Widescreen16x9;
                update_title();
            }

            if (ImGui::Checkbox("Fullscreen (F11)", &settings_.fullscreen)) {
                SDL_SetWindowFullscreen(static_cast<SDL_Window*>(window_), settings_.fullscreen);
            }
            ImGui::Checkbox("Integer Scaling", &settings_.integer_scale);

            const char* fps_items[] = {"50 Hz (Original PAL)", "60 Hz (NTSC / Smooth)", "120 Hz (High Refresh)"};
            int fps_idx = (settings_.target_fps == 50) ? 0 : (settings_.target_fps == 60) ? 1 : 2;
            if (ImGui::Combo("Frame Pacing", &fps_idx, fps_items, 3)) {
                settings_.target_fps = (fps_idx == 0) ? 50 : (fps_idx == 1) ? 60 : 120;
            }
            ImGui::Checkbox("Smooth Motion (F3) - 50/60/120 FPS Interpolation", &settings_.smooth_motion);
            ImGui::TextDisabled("  Interpolates scrolling, aircraft, projectiles & particles while keeping authentic 1990 physics.");
        }

        if (ImGui::CollapsingHeader("GPU CRT Shaders (OpenGL 3.3 / GLSL)", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::vector<std::string> items = {
                "None (Sharp 1990 Pixels)",
                "CRT-Easymode (Crisp Scanlines + Grille)",
                "CRT-Lottes (Shadow Mask + Curvature + Bloom)",
                "CRT-Geom (Warm Curved Amiga 1084S Monitor)"
            };
            for (const auto& p : custom_shader_files_) {
                items.push_back("Custom: " + p.filename().string());
            }
            int selected = (custom_shader_idx_ >= 0 && custom_shader_idx_ < static_cast<int>(custom_shader_files_.size()))
                ? (4 + custom_shader_idx_) : static_cast<int>(settings_.shader);
            const char* preview = items[static_cast<std::size_t>(selected)].c_str();
            if (ImGui::BeginCombo("Shader Preset", preview)) {
                for (int idx = 0; idx < static_cast<int>(items.size()); ++idx) {
                    const bool is_sel = (selected == idx);
                    if (ImGui::Selectable(items[static_cast<std::size_t>(idx)].c_str(), is_sel)) {
                        if (idx < 4) {
                            settings_.shader = static_cast<CrtShaderMode>(idx);
                            settings_.custom_shader_file.clear();
                            custom_shader_idx_ = -1;
                            custom_shader_status_.clear();
                        } else {
                            const int ci = idx - 4;
                            if (load_custom_shader(custom_shader_files_[static_cast<std::size_t>(ci)])) {
                                custom_shader_idx_ = ci;
                                settings_.custom_shader_file = custom_shader_files_[static_cast<std::size_t>(ci)].filename().string();
                            }
                        }
                    }
                    if (is_sel) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::Button("Reload")) {
                scan_custom_shaders();
            }
            if (!custom_shader_status_.empty()) {
                ImGui::TextWrapped("%s", custom_shader_status_.c_str());
            }
            if (settings_.shader != CrtShaderMode::None || custom_shader_idx_ >= 0) {
                ImGui::SliderFloat("Scanline Strength", &settings_.scanline_strength, 0.0f, 0.85f);
                ImGui::SliderFloat("Shadow Mask", &settings_.crt_mask, 0.0f, 0.45f);
                if (settings_.shader == CrtShaderMode::CrtLottes ||
                    settings_.shader == CrtShaderMode::CrtGeom ||
                    custom_shader_idx_ >= 0) {
                    ImGui::SliderFloat("CRT Curvature", &settings_.crt_curvature, 0.0f, 0.20f);
                    ImGui::SliderFloat("Phosphor Bloom", &settings_.crt_bloom, 0.0f, 1.0f);
                }
            }
            ImGui::TextDisabled("Drop custom #version 330 core fragment shaders into shaders/*.glsl");
        }

        if (ImGui::CollapsingHeader("Modern Visual Effects (VFX)")) {
            ImGui::Checkbox("Dynamic Explosion / Muzzle Lighting", &settings_.vfx_dynamic_lighting);
            ImGui::Checkbox("Hit Screen Shake", &settings_.vfx_screen_shake);
            ImGui::Checkbox("Enhanced Explosions & Smoke", &settings_.vfx_enhanced_explosions);
        }

        if (ImGui::CollapsingHeader("Controls & Accessibility (Xbox / PS4 / PS5)", ImGuiTreeNodeFlags_DefaultOpen)) {
            int ctrl = static_cast<int>(settings_.controls);
            ImGui::RadioButton("Classic Amiga 1-Button Joystick", &ctrl, 0);
            ImGui::RadioButton("Modern Assisted (Separate Gun / Ordnance)", &ctrl, 1);
            settings_.controls = static_cast<ControlMode>(ctrl);

            ImGui::Text("Menu & Flight Input Sources:");
            ImGui::Checkbox("Keyboard", &settings_.input_keyboard);
            ImGui::SameLine();
            ImGui::Checkbox("Mouse", &settings_.input_mouse);
            ImGui::SameLine();
            ImGui::Checkbox("Gamepad", &settings_.input_gamepad);

            ImGui::Checkbox("Auto-Takeoff & Turn to Mission (Press T or Y/Triangle)", &settings_.assist_auto_takeoff);
            ImGui::Checkbox("Auto-Landing on Carrier (Press L or RB/R1 in flight)", &settings_.assist_auto_landing);
            ImGui::Checkbox("Intuitive Up/Down Flight (Up Climbs, Release Auto-Levels)", &settings_.assist_intuitive_pitch);
            ImGui::Checkbox("Auto-Slowdown Near Enemy Islands (Turn & Fire freely)", &settings_.assist_island_slowdown);
            if (settings_.assist_island_slowdown) {
                int pct = static_cast<int>(std::round(settings_.island_slowdown_pace * 100.0f));
                if (ImGui::SliderInt("Island Approach Pace (%)", &pct, 50, 100)) {
                    settings_.island_slowdown_pace = static_cast<float>(pct) / 100.0f;
                }
            }
            ImGui::Checkbox("Carrier Landing Glide-Slope Assist", &settings_.assist_carrier_landing);
            ImGui::Checkbox("Torpedo Release Altitude Cue", &settings_.assist_torpedo_cue);
            ImGui::SliderFloat("Analog Stick Deadzone", &settings_.stick_deadzone, 0.05f, 0.60f);
            ImGui::Text("Gamepad: %s", gamepad_summary_.c_str());
            ImGui::TextDisabled("Keys: Arrows/WASD = Move/Fly | Space/Enter/Z = Select/Fire | X = Ordnance | L = Auto-Land | P = Pause");
            ImGui::TextDisabled("Pad: Stick/D-Pad = Move/Fly | A/Cross/RT = Select/Fire | B/Circle = Ordnance | RB/R1 = Auto-Land");
        }

        if (ImGui::CollapsingHeader("Cheats (Built-in 1990 Engine Flags)")) {
            ImGui::Checkbox("Indestructible (Enemy Fire)", &settings_.cheat_indestructible);
            ImGui::TextDisabled("  Immune to AA flak, ship fire, soldiers & enemy fighters; hitting ground/water still crashes.");
            ImGui::Checkbox("Infinite Ordnance (Bombs / Rockets / Torpedoes)", &settings_.cheat_infinite_ammo);
            ImGui::TextDisabled("  Uses original 1990 infinite-ammo flag (machine gun is already unlimited).");
            ImGui::Checkbox("Infinite Fuel", &settings_.cheat_infinite_fuel);
            ImGui::Checkbox("Infinite Lives (Extra Planes)", &settings_.cheat_infinite_lives);
            ImGui::Checkbox("Unlock Classic 1990 'COLIN' Keyboard Cheats", &settings_.cheat_unlock_colin);
            ImGui::TextDisabled("  Enables original Amiga keys: F=Fuel, P=+1 Life, M=Inf. Ammo, C=Weapon, D=Invulnerable.");

            ImGui::Spacing();
            ImGui::Text("Switch Ordnance Mid-Flight:");
            if (ImGui::Button("Bombs"))     cheat_switch_weapon_req_ = 0;
            ImGui::SameLine();
            if (ImGui::Button("Rockets"))   cheat_switch_weapon_req_ = 1;
            ImGui::SameLine();
            if (ImGui::Button("Torpedoes")) cheat_switch_weapon_req_ = 2;

            if (ImGui::Button("Refuel & Repair Oil Now")) cheat_refuel_repair_req_ = true;
            ImGui::SameLine();
            if (ImGui::Button("+1 Extra Life"))           cheat_add_life_req_ = true;
        }

        if (ImGui::CollapsingHeader("Audio (Amiga Paula 4-Channel)")) {
            ImGui::Checkbox("Mute Audio", &settings_.audio_muted);
            ImGui::SliderFloat("Master Volume", &settings_.master_volume, 0.0f, 1.0f);
        }

        if (ImGui::CollapsingHeader("Original Assets (BYOF) & Overrides", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox("Skip Intro on Launch (jump to Select Rank)", &settings_.skip_intro);
            ImGui::Text("Active: %s", settings_.active_asset_label.c_str());
            if (ImGui::Button("Select Original Amiga Asset (.adf / .zip / Disk.1)...")) {
                open_asset_picker();
            }
            if (!picked_asset_status_.empty()) {
                ImGui::TextWrapped("%s", picked_asset_status_.c_str());
            }

            ImGui::Separator();
            if (ImGui::Checkbox("Enable Custom PNG/WAV Overrides (overrides/)", &settings_.custom_image_overrides)) {
                override_rescan_requested_ = true;
            }
            ImGui::Text("Detected in overrides/: %s", override_summary_.c_str());
            if (ImGui::Button("Rescan overrides/")) {
                scan_overrides_summary();
                override_rescan_requested_ = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Export Editable PNGs & WAVs...")) {
                const auto res = wof::assets::export_assets_to_png(asset_root_, "overrides_dump");
                if (res.ok) {
                    export_status_ = "Exported " + std::to_string(res.screens_exported) + " screens, " +
                                     std::to_string(res.sprites_exported) + " sprites (" +
                                     std::to_string(res.banks_exported) + " banks), and " +
                                     std::to_string(res.sounds_exported) + " WAVs to overrides_dump/";
                } else {
                    export_status_ = "Export failed: " + res.error;
                }
            }
            if (!export_status_.empty()) {
                ImGui::TextWrapped("%s", export_status_.c_str());
            }
            ImGui::TextDisabled("Copy edited files from overrides_dump/ to overrides/ and restart/reload level.");

            if (!settings_path_.empty()) {
                ImGui::TextDisabled("Settings auto-saved to: %s", settings_path_.c_str());
            }
            if (ImGui::Button("Save Settings Now")) {
                save_settings();
            }
        }
    }
    ImGui::End();
}

namespace {

// Translate SDL3 scancode to authentic Amiga rawkey code
int sdl_scancode_to_amiga_rawkey(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_UP:        return 0x4c;
        case SDL_SCANCODE_DOWN:      return 0x4d;
        case SDL_SCANCODE_RIGHT:     return 0x4e;
        case SDL_SCANCODE_LEFT:      return 0x4f;
        case SDL_SCANCODE_SPACE:     return 0x40;
        case SDL_SCANCODE_BACKSPACE: return 0x41;
        case SDL_SCANCODE_RETURN:    return 0x44;
        case SDL_SCANCODE_ESCAPE:    return 0x45;
        case SDL_SCANCODE_1: return 0x01; case SDL_SCANCODE_2: return 0x02;
        case SDL_SCANCODE_3: return 0x03; case SDL_SCANCODE_4: return 0x04;
        case SDL_SCANCODE_5: return 0x05; case SDL_SCANCODE_6: return 0x06;
        case SDL_SCANCODE_7: return 0x07; case SDL_SCANCODE_8: return 0x08;
        case SDL_SCANCODE_9: return 0x09; case SDL_SCANCODE_0: return 0x0a;
        case SDL_SCANCODE_Q: return 0x10; case SDL_SCANCODE_W: return 0x11;
        case SDL_SCANCODE_E: return 0x12; case SDL_SCANCODE_R: return 0x13;
        case SDL_SCANCODE_T: return 0x14; case SDL_SCANCODE_Y: return 0x15;
        case SDL_SCANCODE_U: return 0x16; case SDL_SCANCODE_I: return 0x17;
        case SDL_SCANCODE_O: return 0x18; case SDL_SCANCODE_P: return 0x19;
        case SDL_SCANCODE_A: return 0x20; case SDL_SCANCODE_S: return 0x21;
        case SDL_SCANCODE_D: return 0x22; case SDL_SCANCODE_F: return 0x23;
        case SDL_SCANCODE_G: return 0x24; case SDL_SCANCODE_H: return 0x25;
        case SDL_SCANCODE_J: return 0x26; case SDL_SCANCODE_K: return 0x27;
        case SDL_SCANCODE_L: return 0x28;
        case SDL_SCANCODE_Z: return 0x31; case SDL_SCANCODE_X: return 0x32;
        case SDL_SCANCODE_C: return 0x33; case SDL_SCANCODE_V: return 0x34;
        case SDL_SCANCODE_B: return 0x35; case SDL_SCANCODE_N: return 0x36;
        case SDL_SCANCODE_M: return 0x37;
        default: return -1;
    }
}

} // namespace

InputState SdlShell::poll_input() {
    InputState st;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        ImGui_ImplSDL3_ProcessEvent(&ev);

        if (ev.type == SDL_EVENT_QUIT) {
            st.quit = true;
        } else if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) {
            const bool down = (ev.type == SDL_EVENT_KEY_DOWN);
            if (down && !ev.key.repeat) {
                if (ev.key.scancode == SDL_SCANCODE_F1 || ev.key.scancode == SDL_SCANCODE_TAB) {
                    show_menu_ = !show_menu_;
                    continue;
                } else if (ev.key.scancode == SDL_SCANCODE_F2) {
                    settings_.aspect = (settings_.aspect == AspectMode::Original4x3)
                        ? AspectMode::Widescreen16x9 : AspectMode::Original4x3;
                    update_title();
                    continue;
                } else if (ev.key.scancode == SDL_SCANCODE_F3) {
                    settings_.smooth_motion = !settings_.smooth_motion;
                    continue;
                } else if (ev.key.scancode == SDL_SCANCODE_F11) {
                    settings_.fullscreen = !settings_.fullscreen;
                    SDL_SetWindowFullscreen(static_cast<SDL_Window*>(window_), settings_.fullscreen);
                    continue;
                } else if (ev.key.scancode == SDL_SCANCODE_ESCAPE && show_menu_) {
                    show_menu_ = false;
                    continue;
                } else if (ev.key.scancode == SDL_SCANCODE_T && settings_.assist_auto_takeoff && !ImGui::GetIO().WantCaptureKeyboard) {
                    st.trigger_auto_takeoff = true;
                } else if (ev.key.scancode == SDL_SCANCODE_L && settings_.assist_auto_landing && !ImGui::GetIO().WantCaptureKeyboard) {
                    st.trigger_auto_landing = true;
                }
            }
            if (settings_.input_keyboard && !ImGui::GetIO().WantCaptureKeyboard) {
                const int rk = sdl_scancode_to_amiga_rawkey(ev.key.scancode);
                if (rk >= 0) {
                    st.events.push_back({1u, static_cast<uint16_t>(down ? rk : (rk | 0x80)), 0, 0});
                }
            }
        } else if (ev.type == SDL_EVENT_MOUSE_MOTION && settings_.input_mouse && !ImGui::GetIO().WantCaptureMouse) {
            st.events.push_back({2u, 0x00ffu, static_cast<int16_t>(ev.motion.xrel), static_cast<int16_t>(ev.motion.yrel)});
        } else if ((ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                   settings_.input_mouse && !ImGui::GetIO().WantCaptureMouse) {
            const bool down = (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
            if (ev.button.button == SDL_BUTTON_LEFT) {
                st.events.push_back({2u, static_cast<uint16_t>(down ? 0x0068u : 0x00e8u), 0, 0});
            }
        } else if (ev.type == SDL_EVENT_GAMEPAD_ADDED) {
            if (auto* pad = SDL_OpenGamepad(ev.gdevice.which)) {
                gamepads_.push_back(pad);
                const char* name = SDL_GetGamepadName(pad);
                gamepad_summary_ = name ? std::string(name) : "Connected Gamepad";
            }
        } else if (ev.type == SDL_EVENT_GAMEPAD_REMOVED) {
            for (auto it = gamepads_.begin(); it != gamepads_.end(); ++it) {
                if (SDL_GetGamepadID(static_cast<SDL_Gamepad*>(*it)) == ev.gdevice.which) {
                    SDL_CloseGamepad(static_cast<SDL_Gamepad*>(*it));
                    gamepads_.erase(it);
                    break;
                }
            }
            if (gamepads_.empty()) {
                gamepad_summary_ = "None detected (connect Xbox / PS4 / PS5 / Switch pad)";
            } else {
                const char* name = SDL_GetGamepadName(static_cast<SDL_Gamepad*>(gamepads_[0]));
                gamepad_summary_ = name ? std::string(name) : "Connected Gamepad";
            }
        } else if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
            const bool down = (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
            if (down && (ev.gbutton.button == SDL_GAMEPAD_BUTTON_BACK ||
                         ev.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE)) {
                show_menu_ = !show_menu_;
            } else if (down && ev.gbutton.button == SDL_GAMEPAD_BUTTON_NORTH && settings_.assist_auto_takeoff) {
                st.trigger_auto_takeoff = true;
            } else if (down && ev.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER && settings_.assist_auto_landing) {
                st.trigger_auto_landing = true;
            } else if (settings_.input_gamepad) {
                // Also synthesize Amiga rawkeys for menu navigation from Gamepad D-Pad / A / Start
                int rk = -1;
                if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_UP)    rk = 0x4c;
                if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_DOWN)  rk = 0x4d;
                if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) rk = 0x4e;
                if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT)  rk = 0x4f;
                if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH)      rk = 0x44; // Return
                if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_START)      rk = 0x19; // P (Pause)
                if (rk >= 0) {
                    st.events.push_back({1u, static_cast<uint16_t>(down ? rk : (rk | 0x80)), 0, 0});
                }
            }
        }
    }

    if (settings_.input_keyboard && !ImGui::GetIO().WantCaptureKeyboard) {
        const bool* keys = SDL_GetKeyboardState(nullptr);
        st.up       = keys[SDL_SCANCODE_UP]    || keys[SDL_SCANCODE_W];
        st.down     = keys[SDL_SCANCODE_DOWN]  || keys[SDL_SCANCODE_S];
        st.left     = keys[SDL_SCANCODE_LEFT]  || keys[SDL_SCANCODE_A];
        st.right    = keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_D];
        st.fire     = keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_Z] ||
                      keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL] ||
                      keys[SDL_SCANCODE_RETURN];
        st.ordnance = keys[SDL_SCANCODE_X] || keys[SDL_SCANCODE_LSHIFT];
    }

    if (settings_.input_mouse && !ImGui::GetIO().WantCaptureMouse) {
        float mx = 0, my = 0;
        const SDL_MouseButtonFlags mb = SDL_GetMouseState(&mx, &my);
        st.mouse_left = (mb & SDL_BUTTON_LMASK) != 0;
    }

    if (settings_.input_gamepad) {
        const int deadzone = static_cast<int>(settings_.stick_deadzone * 32767.0f);
        for (void* p : gamepads_) {
            auto* pad = static_cast<SDL_Gamepad*>(p);
            if (!pad) continue;
            const Sint16 ax = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
            const Sint16 ay = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
            if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP)    || ay < -deadzone) st.up = true;
            if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN)  || ay >  deadzone) st.down = true;
            if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT)  || ax < -deadzone) st.left = true;
            if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || ax >  deadzone) st.right = true;
            if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH) ||
                SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 6000) {
                st.fire = true;
            }
            if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST) ||
                SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_WEST) ||
                SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 6000) {
                st.ordnance = true;
                if (settings_.controls == ControlMode::ClassicAmiga1Button) st.fire = true;
            }
        }
    }

    return st;
}

uint16_t SdlShell::encode_amiga_joydat(bool up, bool down, bool left, bool right) {
    uint16_t v = 0;
    const bool b1 = right;
    const bool b0 = down ^ right;
    const bool b9 = left;
    const bool b8 = up ^ left;
    if (b0) v |= 0x0001u;
    if (b1) v |= 0x0002u;
    if (b8) v |= 0x0100u;
    if (b9) v |= 0x0200u;
    return v;
}

void SdlShell::present_rgba32(std::span<const uint32_t> pixels, int width, int height) {
    if (!window_ || !gl_ctx_ || width != tex_w_ || height != tex_h_) return;
    ++frame_counter_;

    // Sample playfield brightness spike for optional Hit Screen Shake VFX
    if (settings_.vfx_screen_shake) {
        int hot = 0;
        const int play_px = width * 160;
        for (int i = 0; i < play_px; i += 16) {
            const uint32_t px = pixels[static_cast<std::size_t>(i)];
            const uint8_t r = static_cast<uint8_t>(px & 0xffu);
            const uint8_t g = static_cast<uint8_t>((px >> 8) & 0xffu);
            const uint8_t b = static_cast<uint8_t>((px >> 16) & 0xffu);
            if (r > 210 && g > 140 && b < 110) ++hot;
        }
        const float ratio = static_cast<float>(hot) / static_cast<float>(play_px / 16);
        if (ratio - prev_hot_ratio_ > 0.015f) {
            shake_energy_ = std::min(1.0f, shake_energy_ + 0.65f);
        }
        prev_hot_ratio_ = ratio;
        shake_energy_ *= 0.86f;
    } else {
        shake_energy_ = 0.0f;
    }

    int win_w = 0, win_h = 0;
    SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(window_), &win_w, &win_h);
    if (win_w <= 0 || win_h <= 0) return;

    glViewport(0, 0, win_w, win_h);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    // Upload Amiga framebuffer texture
    glBindTexture(GL_TEXTURE_2D, gl_tex_);
    const bool use_custom_prog = (custom_shader_idx_ >= 0 && custom_gl_prog_ != 0);
    const GLint filter = (!use_custom_prog && settings_.shader == CrtShaderMode::None) ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

    // Compute aspect-corrected viewport (4:3 Authentic vs 16:9 Widescreen)
    const float target_aspect = (settings_.aspect == AspectMode::Original4x3) ? (4.0f / 3.0f) : (16.0f / 9.0f);
    const float win_aspect = static_cast<float>(win_w) / static_cast<float>(win_h);
    float vw = static_cast<float>(win_w);
    float vh = static_cast<float>(win_h);
    if (win_aspect > target_aspect) vw = vh * target_aspect;
    else                            vh = vw / target_aspect;
    if (settings_.integer_scale && vw >= 640.0f && vh >= 400.0f) {
        const float k = std::floor(std::min(vw / 640.0f, vh / 400.0f));
        vw = 640.0f * k;
        vh = (settings_.aspect == AspectMode::Original4x3) ? (480.0f * k) : (360.0f * k);
    }
    const float vx = (static_cast<float>(win_w) - vw) * 0.5f;
    const float vy = (static_cast<float>(win_h) - vh) * 0.5f;

    const GLuint active_prog = use_custom_prog ? custom_gl_prog_ : gl_prog_;
    glViewport(static_cast<GLint>(vx), static_cast<GLint>(vy), static_cast<GLsizei>(vw), static_cast<GLsizei>(vh));
    g_gl.UseProgram(active_prog);
    g_gl.ActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gl_tex_);
    auto set_i = [&](const char* n, int v) {
        const GLint loc = g_gl.GetUniformLocation(active_prog, n);
        if (loc >= 0) g_gl.Uniform1i(loc, v);
    };
    auto set_f = [&](const char* n, float v) {
        const GLint loc = g_gl.GetUniformLocation(active_prog, n);
        if (loc >= 0) g_gl.Uniform1f(loc, v);
    };
    auto set_2f = [&](const char* n, float a, float b) {
        const GLint loc = g_gl.GetUniformLocation(active_prog, n);
        if (loc >= 0) g_gl.Uniform2f(loc, a, b);
    };
    set_i("u_tex", 0);
    set_2f("u_tex_size", static_cast<float>(width), static_cast<float>(height));
    set_2f("u_out_size", vw, vh);
    set_i("u_mode", static_cast<int>(settings_.shader));
    set_f("u_scanline", settings_.scanline_strength);
    set_f("u_curvature", settings_.crt_curvature);
    set_f("u_bloom", settings_.crt_bloom);
    set_f("u_mask", settings_.crt_mask);
    set_f("u_time", static_cast<float>(SDL_GetTicks()) * 0.001f);
    set_i("u_vfx_lighting", (settings_.vfx_dynamic_lighting || settings_.vfx_enhanced_explosions) ? 1 : 0);

    const float sx = shake_energy_ * 0.008f * std::sin(static_cast<float>(frame_counter_) * 1.9f);
    const float sy = shake_energy_ * 0.008f * std::cos(static_cast<float>(frame_counter_) * 2.3f);
    set_2f("u_shake", sx, sy);

    g_gl.BindVertexArray(gl_vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    g_gl.BindVertexArray(0);
    g_gl.UseProgram(0);

    // ImGui HUD assists & Recomp Menu
    glViewport(0, 0, win_w, win_h);
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    draw_hud_assists(vx, vy, vw, vh);

    if (!hud_banner_.empty()) {
        ImGui::SetNextWindowPos(ImVec2(vx + vw * 0.5f, vy + 20.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::SetNextWindowBgAlpha(0.70f);
        ImGui::Begin("##autopilot_banner", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs);
        ImGui::TextColored(ImVec4(1.0f, 0.9f, 0.3f, 1.0f), "%s", hud_banner_.c_str());
        ImGui::End();
    }

    if (show_menu_) {
        draw_recomp_menu();
    } else {
        ImGui::SetNextWindowPos(ImVec2(8, 8));
        ImGui::SetNextWindowBgAlpha(0.35f);
        ImGui::Begin("##hint", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs);
        ImGui::Text("F1 / Tab / Share: Recomp Menu");
        ImGui::End();
    }

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    SDL_GL_SwapWindow(static_cast<SDL_Window*>(window_));
}

void SdlShell::push_audio_stereo(const int16_t* samples_lr, int num_frames) {
    if (!audio_stream_ || num_frames <= 0) return;
    auto* stream = static_cast<SDL_AudioStream*>(audio_stream_);
    if (SDL_GetAudioStreamQueued(stream) < 44100 * 4 / 8) {
        SDL_PutAudioStreamData(stream, samples_lr, num_frames * 2 * static_cast<int>(sizeof(int16_t)));
    }
}

void SdlShell::pace_frame(int override_fps) {
    const int fps = (override_fps > 0) ? override_fps : (settings_.target_fps > 0 ? settings_.target_fps : 50);
    const uint64_t target_ns = 1000000000ull / static_cast<uint64_t>(fps);
    const uint64_t now = SDL_GetTicksNS();
    if (now < last_frame_ns_ + target_ns) {
        SDL_DelayPrecise((last_frame_ns_ + target_ns) - now);
    }
    last_frame_ns_ = SDL_GetTicksNS();
}

} // namespace wof::platform
