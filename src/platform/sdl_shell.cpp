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
using PFN_glUniform3f           = void   (APIENTRY*)(GLint, GLfloat, GLfloat, GLfloat);
using PFN_glUniform4f           = void   (APIENTRY*)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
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
    PFN_glUniform3f          Uniform3f = nullptr;
    PFN_glUniform4f          Uniform4f = nullptr;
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
        Uniform3f          = reinterpret_cast<PFN_glUniform3f>(get("glUniform3f"));
        Uniform4f          = reinterpret_cast<PFN_glUniform4f>(get("glUniform4f"));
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
            char log[1024] = {};
            if (g_gl.GetShaderInfoLog) g_gl.GetShaderInfoLog(sh, sizeof(log) - 1, nullptr, log);
            std::cerr << "Built-in shader compile error: " << log << "\n";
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
    if (!linked) {
        char log[1024] = {};
        if (g_gl.GetProgramInfoLog) g_gl.GetProgramInfoLog(gl_prog_, sizeof(log) - 1, nullptr, log);
        std::cerr << "Built-in shader link error: " << log << "\n";
        return false;
    }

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
    bool saw_vfx_atmosphere = false;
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
            else if (k == "vfx_atmosphere")        { settings_.vfx_atmosphere = (std::stoi(v) != 0); saw_vfx_atmosphere = true; }
            else if (k == "vfx_intensity")         settings_.vfx_intensity = std::clamp(std::stof(v), 0.25f, 1.50f);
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
    // Upgrade older settings.ini files smoothly: if the user already enabled VFX, turn on the new atmosphere layer too.
    if (!saw_vfx_atmosphere && (settings_.vfx_dynamic_lighting || settings_.vfx_enhanced_explosions)) {
        settings_.vfx_atmosphere = true;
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
        << "vfx_atmosphere=" << (settings_.vfx_atmosphere ? 1 : 0) << "\n"
        << "vfx_intensity=" << settings_.vfx_intensity << "\n"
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
    settings_.vfx_atmosphere = false;
    settings_.vfx_intensity = 1.0f;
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
    settings_.vfx_atmosphere = true;
    settings_.vfx_intensity = 1.0f;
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

        if (ImGui::CollapsingHeader("Modern Visual Effects (VFX)", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox("Atmospheric Pacific Sky & Ocean Shimmer", &settings_.vfx_atmosphere);
            ImGui::TextDisabled("  Sunlit Pacific sky gradient, parallax sun & cirrus clouds, and shimmering ocean waves.");
            ImGui::Checkbox("Dynamic Point Lighting & Wide Fire Bloom", &settings_.vfx_dynamic_lighting);
            ImGui::TextDisabled("  Real-time 2D GPU lights from blasts, rockets & gunfire with ocean firelight reflections.");
            ImGui::Checkbox("HD Explosions, Shockwaves, Embers, Trails & Smoke", &settings_.vfx_enhanced_explosions);
            ImGui::TextDisabled("  60/120 FPS fireballs, shockwave rings, sparks, water plumes, rocket trails, contrails & oil smoke.");
            ImGui::Checkbox("Dynamic Explosion & Impact Screen Shake", &settings_.vfx_screen_shake);
            int vfx_pct = static_cast<int>(std::round(settings_.vfx_intensity * 100.0f));
            if (ImGui::SliderInt("VFX Intensity (%)", &vfx_pct, 25, 150)) {
                settings_.vfx_intensity = static_cast<float>(vfx_pct) / 100.0f;
            }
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

void SdlShell::spawn_vfx_explosion(float wx, float wy, float scale, bool water_splash) {
    auto next_rand = [&]() -> float {
        vfx_rng_ = vfx_rng_ * 1664525u + 1013904223u;
        return static_cast<float>((vfx_rng_ >> 8) & 0x00ffffffu) / 16777216.0f;
    };
    auto rand_range = [&](float lo, float hi) -> float {
        return lo + (hi - lo) * next_rand();
    };

    const float inten = std::clamp(settings_.vfx_intensity, 0.25f, 1.50f);

    if (settings_.vfx_dynamic_lighting) {
        VfxLight l;
        l.wx = wx;
        l.wy = wy;
        l.radius = std::clamp((0.24f + 0.14f * scale) * (0.85f + 0.15f * inten), 0.16f, 0.48f);
        l.intensity = water_splash ? (0.65f * scale) : (1.15f * scale);
        l.life = water_splash ? 0.28f : (0.38f + 0.12f * scale);
        if (water_splash) {
            l.r = 0.55f; l.g = 0.88f; l.b = 1.0f;
        } else {
            l.r = 1.0f; l.g = 0.54f; l.b = 0.14f;
        }
        if (vfx_lights_.size() < 24) vfx_lights_.push_back(l);
    }

    if (!settings_.vfx_enhanced_explosions) return;

    auto push_p = [&](const VfxParticle& p) {
        if (vfx_particles_.size() < 520) vfx_particles_.push_back(p);
    };

    if (water_splash) {
        // Tall Pacific sea-foam geyser & mist plumes (no awkward vertical shockwave circle)
        const int drops = std::clamp(static_cast<int>(std::round(24.0f * scale * inten)), 12, 34);
        for (int i = 0; i < drops; ++i) {
            VfxParticle p;
            p.kind = VfxParticle::Kind::WaterSpray;
            p.wx = wx + rand_range(-4.5f, 4.5f) * scale;
            p.wy = std::max(wy, 2.0f) + rand_range(0.0f, 3.0f);
            p.vx = rand_range(-28.0f, 28.0f) * scale;
            p.vy = rand_range(55.0f, 150.0f) * scale;
            p.life = rand_range(0.42f, 0.82f);
            p.size = rand_range(1.6f, 3.4f) * scale;
            p.end_size = p.size * 2.1f;
            const bool foam = (i % 3 != 0);
            p.r = foam ? 0.94f : 0.42f;
            p.g = foam ? 0.98f : 0.84f;
            p.b = 1.0f;
            p.a = rand_range(0.48f, 0.78f);
            push_p(p);
        }
        return;
    }

    // 1. Expanding golden-white shockwave ring
    {
        VfxParticle sw;
        sw.kind = VfxParticle::Kind::Shockwave;
        sw.wx = wx; sw.wy = wy;
        sw.life = 0.28f + 0.08f * scale;
        sw.size = 3.0f * scale;
        sw.end_size = 34.0f * scale;
        sw.r = 1.0f; sw.g = 0.88f; sw.b = 0.52f; sw.a = 0.95f;
        push_p(sw);
    }

    // 2. Layered incandescent fireball puffs
    const int puffs = std::clamp(static_cast<int>(std::round(5.0f * scale * inten)), 3, 9);
    for (int i = 0; i < puffs; ++i) {
        VfxParticle p;
        p.kind = VfxParticle::Kind::Fireball;
        p.wx = wx + rand_range(-5.5f, 5.5f) * scale;
        p.wy = wy + rand_range(-4.0f, 5.0f) * scale;
        p.vx = rand_range(-24.0f, 24.0f) * scale;
        p.vy = rand_range(6.0f, 32.0f) * scale;
        p.life = rand_range(0.24f, 0.48f);
        p.size = rand_range(4.5f, 8.5f) * scale;
        p.end_size = rand_range(13.0f, 22.0f) * scale;
        p.r = 1.0f; p.g = rand_range(0.42f, 0.78f); p.b = rand_range(0.06f, 0.22f); p.a = 0.92f;
        push_p(p);
    }

    // 3. High-velocity glowing sparks / embers
    const int sparks = std::clamp(static_cast<int>(std::round(16.0f * scale * inten)), 8, 28);
    for (int i = 0; i < sparks; ++i) {
        const float ang = rand_range(0.0f, 6.2831853f);
        const float spd = rand_range(45.0f, 155.0f) * scale;
        VfxParticle p;
        p.kind = VfxParticle::Kind::Ember;
        p.wx = wx + std::cos(ang) * 2.0f;
        p.wy = wy + std::sin(ang) * 2.0f;
        p.vx = std::cos(ang) * spd;
        p.vy = std::sin(ang) * spd + 24.0f * scale;
        p.life = rand_range(0.32f, 0.78f);
        p.size = rand_range(1.6f, 3.0f);
        p.end_size = 0.8f;
        p.r = 1.0f; p.g = rand_range(0.55f, 0.95f); p.b = rand_range(0.15f, 0.45f); p.a = 1.0f;
        push_p(p);
    }

    // 4. Rising dark billowing smoke plume
    const int smokes = std::clamp(static_cast<int>(std::round(7.0f * scale * inten)), 4, 12);
    for (int i = 0; i < smokes; ++i) {
        VfxParticle p;
        p.kind = VfxParticle::Kind::Smoke;
        p.wx = wx + rand_range(-7.0f, 7.0f) * scale;
        p.wy = wy + rand_range(-2.0f, 7.0f) * scale;
        p.vx = rand_range(-16.0f, 16.0f);
        p.vy = rand_range(14.0f, 38.0f) * scale;
        p.life = rand_range(0.80f, 1.55f);
        p.size = rand_range(5.0f, 9.0f) * scale;
        p.end_size = rand_range(16.0f, 28.0f) * scale;
        const float shade = rand_range(0.12f, 0.26f);
        p.r = shade; p.g = shade; p.b = shade + 0.03f; p.a = rand_range(0.55f, 0.78f);
        push_p(p);
    }
}

void SdlShell::update_vfx(const VfxTelemetry& telem, float dt_sec) {
    dt_sec = std::clamp(dt_sec, 0.001f, 0.05f);
    vfx_telem_ = telem;

    auto next_rand = [&]() -> float {
        vfx_rng_ = vfx_rng_ * 1664525u + 1013904223u;
        return static_cast<float>((vfx_rng_ >> 8) & 0x00ffffffu) / 16777216.0f;
    };
    auto rand_range = [&](float lo, float hi) -> float {
        return lo + (hi - lo) * next_rand();
    };
    auto push_p = [&](const VfxParticle& p) {
        if (vfx_particles_.size() < 520) vfx_particles_.push_back(p);
    };

    if (!telem.in_gameplay) {
        vfx_particles_.clear();
        vfx_lights_.clear();
        for (int i = 0; i < 16; ++i) prev_projs_[i] = {};
        prev_oil_ = 0x80;
        prev_vfx_plane_state_ = -1;
        shake_energy_ = 0.0f;
        damage_flash_ = 0.0f;
        return;
    }

    const float inten = std::clamp(settings_.vfx_intensity, 0.25f, 1.50f);
    const bool any_vfx = settings_.vfx_enhanced_explosions || settings_.vfx_dynamic_lighting || settings_.vfx_screen_shake;

    auto add_shake_at = [&](float wx, float wy, float power) {
        if (!settings_.vfx_screen_shake) return;
        const float dx = wx - static_cast<float>(telem.plane_x);
        const float dy = wy - static_cast<float>(telem.plane_y);
        const float dist = std::sqrt(dx * dx + dy * dy);
        const float prox = std::clamp(1.0f - dist / 460.0f, 0.18f, 1.0f);
        shake_energy_ = std::min(1.0f, shake_energy_ + power * prox * inten);
    };

    if (any_vfx) {
        // 1. Detect projectile detonations (bomb / rocket / torpedo / flak vanished!)
        for (int i = 0; i < 16; ++i) {
            const auto& cur = telem.projectiles[i];
            const auto& prv = prev_projs_[i];
            if (prv.active && !cur.active) {
                const bool water = (prv.y <= 18);
                const float sc = (prv.type == 2) ? 1.35f : ((prv.type == 1) ? 1.15f : 1.05f);
                spawn_vfx_explosion(static_cast<float>(prv.x), static_cast<float>(prv.y), sc, water);
                add_shake_at(static_cast<float>(prv.x), static_cast<float>(prv.y), water ? 0.45f : 0.78f);
            }
        }

        // 2. Newly spawned explosions from wings's 40-slot blast pool (buildings, bunkers, ships, Zeros, AA!)
        const int n_blasts = std::clamp(telem.new_blast_count, 0, 8);
        for (int i = 0; i < n_blasts; ++i) {
            const float bx = static_cast<float>(telem.new_blast_x[i]);
            const float by = static_cast<float>(telem.new_blast_y[i]);
            const bool water = (by <= 14.0f);
            spawn_vfx_explosion(bx, by, 1.0f, water);
            add_shake_at(bx, by, water ? 0.40f : 0.65f);
        }

        // 3. Battle damage (Hellcat hit -> oil dropped!)
        if (prev_vfx_plane_state_ >= 0 && telem.oil < prev_oil_ && telem.oil >= 0 && prev_oil_ <= 0x80) {
            if (settings_.vfx_screen_shake) {
                shake_energy_ = std::min(1.0f, shake_energy_ + 0.85f * inten);
            }
            if (settings_.vfx_dynamic_lighting || settings_.vfx_screen_shake) {
                damage_flash_ = std::min(1.0f, damage_flash_ + 0.90f * inten);
            }
            spawn_vfx_explosion(static_cast<float>(telem.plane_x), static_cast<float>(telem.plane_y), 0.75f, false);
        }

        // 4. Carrier deck touchdown thump + tire smoke
        if (prev_vfx_plane_state_ == 0 && (telem.plane_state == 1 || telem.plane_state == 7)) {
            if (settings_.vfx_screen_shake) {
                shake_energy_ = std::min(1.0f, shake_energy_ + 0.38f * inten);
            }
            if (settings_.vfx_enhanced_explosions) {
                for (int k = 0; k < 5; ++k) {
                    VfxParticle p;
                    p.kind = VfxParticle::Kind::Smoke;
                    p.wx = static_cast<float>(telem.plane_x) + rand_range(-8.0f, 8.0f);
                    p.wy = static_cast<float>(telem.plane_y) - 4.0f;
                    p.vx = static_cast<float>(-telem.plane_facing) * rand_range(18.0f, 45.0f);
                    p.vy = rand_range(6.0f, 20.0f);
                    p.life = rand_range(0.35f, 0.65f);
                    p.size = 3.0f; p.end_size = 10.0f;
                    p.r = 0.82f; p.g = 0.84f; p.b = 0.88f; p.a = 0.55f;
                    push_p(p);
                }
            }
        }

        // 5. Continuous emitters (rate-limited cleanly to ~60 Hz so 120 FPS stays balanced!)
        vfx_emit_accum_ += dt_sec;
        constexpr float kEmitStep = 1.0f / 60.0f;
        int emit_ticks = 0;
        while (vfx_emit_accum_ >= kEmitStep && emit_ticks < 2) {
            vfx_emit_accum_ -= kEmitStep;
            ++emit_ticks;

            const float px = static_cast<float>(telem.plane_x);
            const float py = static_cast<float>(telem.plane_y);
            const float dir = (telem.plane_facing >= 0) ? 1.0f : -1.0f;

            // Active rocket exhaust flames + smoke & torpedo wakes
            for (int i = 0; i < 16; ++i) {
                const auto& pr = telem.projectiles[i];
                if (!pr.active) continue;
                if (pr.type == 1) {
                    // Tight, crisp rocket exhaust flame + expanding delicate white smoke contrail + live GPU point light
                    if (settings_.vfx_enhanced_explosions) {
                        VfxParticle f;
                        f.kind = VfxParticle::Kind::Fireball;
                        f.wx = static_cast<float>(pr.x) + rand_range(-0.8f, 0.8f);
                        f.wy = static_cast<float>(pr.y) + rand_range(-0.8f, 0.8f);
                        f.vx = rand_range(-8.0f, 8.0f);
                        f.vy = rand_range(-4.0f, 6.0f);
                        f.life = 0.09f;
                        f.size = 2.0f; f.end_size = 3.6f;
                        f.r = 1.0f; f.g = 0.78f; f.b = 0.25f; f.a = 0.85f;
                        push_p(f);

                        VfxParticle sm;
                        sm.kind = VfxParticle::Kind::Smoke;
                        sm.wx = static_cast<float>(pr.x);
                        sm.wy = static_cast<float>(pr.y);
                        sm.vx = rand_range(-6.0f, 6.0f);
                        sm.vy = rand_range(3.0f, 10.0f);
                        sm.life = 0.45f;
                        sm.size = 1.6f; sm.end_size = 6.5f;
                        sm.r = 0.90f; sm.g = 0.91f; sm.b = 0.94f; sm.a = 0.36f;
                        push_p(sm);
                    }
                    if (settings_.vfx_dynamic_lighting && vfx_lights_.size() < 24) {
                        VfxLight rl;
                        rl.wx = static_cast<float>(pr.x);
                        rl.wy = static_cast<float>(pr.y);
                        rl.radius = 0.16f;
                        rl.intensity = 0.70f;
                        rl.life = 0.05f;
                        rl.r = 1.0f; rl.g = 0.62f; rl.b = 0.18f;
                        vfx_lights_.push_back(rl);
                    }
                } else if (pr.type == 2 && pr.y <= 22 && settings_.vfx_enhanced_explosions) {
                    // Torpedo foaming wake along ocean surface
                    VfxParticle w;
                    w.kind = VfxParticle::Kind::WaterSpray;
                    w.wx = static_cast<float>(pr.x) + rand_range(-2.0f, 2.0f);
                    w.wy = std::max(static_cast<float>(pr.y), 2.0f);
                    w.vx = rand_range(-12.0f, 12.0f);
                    w.vy = rand_range(16.0f, 38.0f);
                    w.life = 0.34f;
                    w.size = 2.0f; w.end_size = 4.8f;
                    w.r = 0.85f; w.g = 0.97f; w.b = 1.0f; w.a = 0.72f;
                    push_p(w);
                }
            }

            // Hellcat airborne effects (muzzle flash, contrails, damaged oil smoke)
            if (telem.plane_state == 0) {
                const float pitch_rad = std::clamp(static_cast<float>(telem.plane_pitch) / 3600.0f, -0.85f, 0.85f);
                const float nx = px + dir * 13.0f * std::cos(pitch_rad);
                const float ny = py + 13.0f * std::sin(pitch_rad);

                // Machine gun muzzle flash + subtle recoil vibration + dynamic nose light
                if (telem.firing_gun && (frame_counter_ % 2 == 0)) {
                    if (settings_.vfx_enhanced_explosions) {
                        VfxParticle mf;
                        mf.kind = VfxParticle::Kind::Muzzle;
                        mf.wx = nx; mf.wy = ny;
                        mf.vx = dir * 24.0f; mf.vy = 24.0f * std::sin(pitch_rad);
                        mf.life = 0.065f;
                        mf.size = 5.5f * inten; mf.end_size = 9.5f * inten;
                        mf.r = 1.0f; mf.g = 0.90f; mf.b = 0.42f; mf.a = 0.95f;
                        push_p(mf);

                        // Crisp glowing tracer streak
                        VfxParticle tr;
                        tr.kind = VfxParticle::Kind::Ember;
                        tr.wx = nx; tr.wy = ny;
                        tr.vx = dir * (280.0f + rand_range(-20.0f, 20.0f)) * std::cos(pitch_rad);
                        tr.vy = 280.0f * std::sin(pitch_rad) + rand_range(-14.0f, 14.0f);
                        tr.life = 0.14f;
                        tr.size = 1.8f; tr.end_size = 1.0f;
                        tr.r = 1.0f; tr.g = 0.94f; tr.b = 0.55f; tr.a = 0.95f;
                        push_p(tr);
                    }
                    if (settings_.vfx_dynamic_lighting && vfx_lights_.size() < 24) {
                        VfxLight ml;
                        ml.wx = nx; ml.wy = ny;
                        ml.radius = 0.17f;
                        ml.intensity = 0.62f;
                        ml.life = 0.055f;
                        ml.r = 1.0f; ml.g = 0.80f; ml.b = 0.32f;
                        vfx_lights_.push_back(ml);
                    }
                    if (settings_.vfx_screen_shake) {
                        shake_energy_ = std::max(shake_energy_, 0.09f * inten);
                    }
                }

                // High-speed wingtip condensation contrail
                if (settings_.vfx_enhanced_explosions && telem.plane_speed > 1160) {
                    VfxParticle ct;
                    ct.kind = VfxParticle::Kind::Contrail;
                    ct.wx = px - dir * 11.0f;
                    ct.wy = py - 8.0f * std::sin(pitch_rad) + rand_range(-1.0f, 1.0f);
                    ct.vx = -dir * 12.0f;
                    ct.vy = rand_range(-2.0f, 2.0f);
                    ct.life = 0.42f;
                    ct.size = 1.6f; ct.end_size = 4.6f;
                    ct.r = 0.94f; ct.g = 0.97f; ct.b = 1.0f; ct.a = 0.34f;
                    push_p(ct);
                }

                // Battle-damaged dark oil smoke & occasional engine sparks
                if (settings_.vfx_enhanced_explosions && telem.oil < 0x76 && telem.oil >= 0) {
                    const float dmg = std::clamp(static_cast<float>(0x78 - telem.oil) / 90.0f, 0.25f, 1.0f);
                    if (next_rand() < 0.45f + 0.50f * dmg) {
                        VfxParticle sm;
                        sm.kind = VfxParticle::Kind::Smoke;
                        sm.wx = px - dir * 6.0f + rand_range(-2.0f, 2.0f);
                        sm.wy = py + rand_range(-2.0f, 2.0f);
                        sm.vx = -dir * rand_range(16.0f, 34.0f);
                        sm.vy = rand_range(8.0f, 24.0f);
                        sm.life = rand_range(0.55f, 1.05f);
                        sm.size = 3.2f + 2.4f * dmg;
                        sm.end_size = 12.0f + 9.0f * dmg;
                        const float c = 0.10f + 0.10f * (1.0f - dmg);
                        sm.r = c; sm.g = c; sm.b = c + 0.02f; sm.a = 0.50f + 0.30f * dmg;
                        push_p(sm);
                    }
                    if (dmg > 0.55f && next_rand() < 0.25f * dmg) {
                        VfxParticle sp;
                        sp.kind = VfxParticle::Kind::Ember;
                        sp.wx = px - dir * 4.0f; sp.wy = py;
                        sp.vx = -dir * rand_range(35.0f, 80.0f);
                        sp.vy = rand_range(-18.0f, 28.0f);
                        sp.life = 0.30f;
                        sp.size = 1.8f; sp.end_size = 0.8f;
                        sp.r = 1.0f; sp.g = 0.55f; sp.b = 0.10f; sp.a = 0.95f;
                        push_p(sp);
                    }
                }
            }
        }
    } else {
        vfx_particles_.clear();
        vfx_lights_.clear();
    }

    // 6. Integrate all live particles at full 60/120 FPS
    std::size_t w_idx = 0;
    for (std::size_t i = 0; i < vfx_particles_.size(); ++i) {
        auto& p = vfx_particles_[i];
        p.age += dt_sec;
        if (p.age >= p.life) continue;

        p.wx += p.vx * dt_sec;
        p.wy += p.vy * dt_sec;
        switch (p.kind) {
            case VfxParticle::Kind::Ember:
                p.vy -= 145.0f * dt_sec;
                p.vx *= std::pow(0.45f, dt_sec);
                break;
            case VfxParticle::Kind::WaterSpray:
                p.vy -= 195.0f * dt_sec;
                p.vx *= std::pow(0.60f, dt_sec);
                break;
            case VfxParticle::Kind::Smoke:
                p.vy += 12.0f * dt_sec;
                p.vx *= std::pow(0.35f, dt_sec);
                break;
            case VfxParticle::Kind::Fireball:
                p.vy += 18.0f * dt_sec;
                p.vx *= std::pow(0.25f, dt_sec);
                break;
            default:
                break;
        }
        vfx_particles_[w_idx++] = p;
    }
    vfx_particles_.resize(w_idx);

    // 7. Age point lights
    std::size_t lw_idx = 0;
    for (std::size_t i = 0; i < vfx_lights_.size(); ++i) {
        auto& l = vfx_lights_[i];
        l.age += dt_sec;
        if (l.age >= l.life) continue;
        vfx_lights_[lw_idx++] = l;
    }
    vfx_lights_.resize(lw_idx);

    // 8. Smooth exponential decay for screen shake & damage edge flash
    if (settings_.vfx_screen_shake) {
        shake_energy_ *= std::pow(0.015f, dt_sec);
        if (shake_energy_ < 0.002f) shake_energy_ = 0.0f;
    } else {
        shake_energy_ = 0.0f;
    }
    damage_flash_ *= std::pow(0.008f, dt_sec);
    if (damage_flash_ < 0.005f) damage_flash_ = 0.0f;

    for (int i = 0; i < 16; ++i) prev_projs_[i] = telem.projectiles[i];
    prev_oil_ = telem.oil;
    prev_vfx_plane_state_ = telem.plane_state;
}

void SdlShell::draw_vfx_particles(float vx, float vy, float vw, float vh) {
    if (!vfx_telem_.in_gameplay || !settings_.vfx_enhanced_explosions || vfx_particles_.empty()) return;

    auto* dl = ImGui::GetBackgroundDrawList();
    const float play_h = vh * 0.810f; // Clip strictly above cockpit HUD (raw line 162/200)
    dl->PushClipRect(ImVec2(vx, vy), ImVec2(vx + vw, vy + play_h), true);

    const float inten = std::clamp(settings_.vfx_intensity, 0.25f, 1.50f);
    const float zoom_div = (vfx_telem_.zoom_shift != 0) ? static_cast<float>(1 << vfx_telem_.zoom_shift) : 1.0f;
    const float px_scale = (vw / 320.0f) * ((vfx_telem_.zoom_shift != 0) ? 0.35f : 1.0f);

    // Match the exact screen-shake displacement applied to the OpenGL quad!
    const float shake_u = shake_energy_ * 0.010f * std::sin(static_cast<float>(frame_counter_) * 1.9f);
    const float shake_v = shake_energy_ * 0.010f * std::cos(static_cast<float>(frame_counter_) * 2.3f);

    auto world_to_screen = [&](float wx, float wy) -> ImVec2 {
        const float sx = (wx - static_cast<float>(vfx_telem_.cam_x)) / zoom_div;
        const float sy = (static_cast<float>(vfx_telem_.cam_y) - wy) / zoom_div;
        return ImVec2(
            vx + (sx / 320.0f - shake_u) * vw,
            vy + (sy / 200.0f - shake_v) * vh
        );
    };

    auto to_col = [&](float r, float g, float b, float a) -> ImU32 {
        return IM_COL32(
            static_cast<int>(std::clamp(r, 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(g, 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(b, 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(a * inten, 0.0f, 1.0f) * 255.0f)
        );
    };

    // Pass 1: Soft volumetric Smoke, WaterSpray, and Contrails (4-layer feathered gradients)
    for (const auto& p : vfx_particles_) {
        if (p.kind != VfxParticle::Kind::Smoke &&
            p.kind != VfxParticle::Kind::WaterSpray &&
            p.kind != VfxParticle::Kind::Contrail) continue;
        const float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
        const float fade = (1.0f - t) * (1.0f - t);
        const float rad = (p.size + (p.end_size - p.size) * t) * px_scale;
        const ImVec2 sp = world_to_screen(p.wx, p.wy);
        if (sp.x < vx - rad * 1.4f || sp.x > vx + vw + rad * 1.4f ||
            sp.y < vy - rad * 1.4f || sp.y > vy + play_h + rad * 1.4f) continue;

        dl->AddCircleFilled(sp, rad * 1.25f, to_col(p.r, p.g, p.b, p.a * fade * 0.14f), 16);
        dl->AddCircleFilled(sp, rad * 0.92f, to_col(p.r, p.g, p.b, p.a * fade * 0.24f), 14);
        dl->AddCircleFilled(sp, rad * 0.62f, to_col(p.r * 1.08f, p.g * 1.08f, p.b * 1.08f, p.a * fade * 0.30f), 12);
        dl->AddCircleFilled(sp, rad * 0.34f, to_col(p.r * 1.18f, p.g * 1.18f, p.b * 1.18f, p.a * fade * 0.26f), 10);
    }

    // Pass 2: Luminous Fireballs, Shockwaves, Muzzle Flashes, and Embers
    for (const auto& p : vfx_particles_) {
        if (p.kind == VfxParticle::Kind::Smoke ||
            p.kind == VfxParticle::Kind::WaterSpray ||
            p.kind == VfxParticle::Kind::Contrail) continue;
        const float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
        const float fade = 1.0f - t;
        const float rad = (p.size + (p.end_size - p.size) * std::sqrt(t)) * px_scale;
        const ImVec2 sp = world_to_screen(p.wx, p.wy);
        if (sp.x < vx - rad * 2.0f || sp.x > vx + vw + rad * 2.0f ||
            sp.y < vy - rad * 2.0f || sp.y > vy + play_h + rad * 2.0f) continue;

        if (p.kind == VfxParticle::Kind::Shockwave) {
            const float thick = std::max(1.2f, (2.6f * fade) * (px_scale * 0.30f));
            dl->AddCircle(sp, rad, to_col(p.r, p.g, p.b, p.a * fade * fade * 0.45f), 32, thick * 2.2f);
            dl->AddCircle(sp, rad, to_col(1.0f, 0.96f, 0.80f, p.a * fade * 0.72f), 32, thick * 0.8f);
        } else if (p.kind == VfxParticle::Kind::Fireball) {
            // Volumetric 5-step soft incandescent fireball glow (crimson mist -> orange -> gold -> white-hot)
            dl->AddCircleFilled(sp, rad * 1.55f, to_col(0.95f, 0.22f, 0.03f, p.a * fade * fade * 0.14f), 18);
            dl->AddCircleFilled(sp, rad * 1.18f, to_col(1.00f, 0.38f, 0.06f, p.a * fade * fade * 0.26f), 16);
            dl->AddCircleFilled(sp, rad * 0.86f, to_col(p.r, p.g, p.b, p.a * fade * 0.44f), 14);
            dl->AddCircleFilled(sp, rad * 0.56f, to_col(1.00f, 0.82f, 0.32f, p.a * fade * 0.52f), 12);
            if (t < 0.60f) {
                const float core_a = (1.0f - t / 0.60f) * 0.85f;
                dl->AddCircleFilled(sp, rad * 0.32f, to_col(1.0f, 0.99f, 0.88f, core_a), 10);
            }
        } else if (p.kind == VfxParticle::Kind::Muzzle) {
            // Crisp golden starburst at the Hellcat nose guns
            dl->AddCircleFilled(sp, rad * 1.15f, to_col(1.0f, 0.65f, 0.12f, p.a * fade * 0.45f), 12);
            dl->AddCircleFilled(sp, rad * 0.55f, to_col(1.0f, 0.98f, 0.80f, p.a * fade * 0.95f), 10);
            const float ray = rad * 1.65f;
            dl->AddLine(ImVec2(sp.x - ray, sp.y), ImVec2(sp.x + ray, sp.y), to_col(1.0f, 0.92f, 0.50f, p.a * fade * 0.85f), std::max(1.5f, px_scale * 0.5f));
            dl->AddLine(ImVec2(sp.x, sp.y - ray * 0.65f), ImVec2(sp.x, sp.y + ray * 0.65f), to_col(1.0f, 0.92f, 0.50f, p.a * fade * 0.75f), std::max(1.5f, px_scale * 0.4f));
        } else if (p.kind == VfxParticle::Kind::Ember) {
            // Velocity-aligned glowing spark streak
            const ImVec2 tail = world_to_screen(p.wx - p.vx * 0.032f, p.wy - p.vy * 0.032f);
            const float w = std::max(1.4f, p.size * px_scale * 0.35f);
            dl->AddLine(tail, sp, to_col(1.0f, 0.45f, 0.08f, p.a * fade * 0.55f), w * 2.2f);
            dl->AddLine(tail, sp, to_col(1.0f, 0.96f, 0.72f, p.a * fade * 0.98f), w);
        }
    }

    dl->PopClipRect();
}

void SdlShell::present_rgba32(std::span<const uint32_t> pixels, int width, int height) {
    if (!window_ || !gl_ctx_ || width != tex_w_ || height != tex_h_) return;
    ++frame_counter_;

    // Coarse playfield scan for hot orange/yellow explosion centroids (fallback GPU lights + shake)
    struct FallbackLight { float u = 0.0f, v = 0.0f, strength = 0.0f; };
    FallbackLight fb_lights[2] = {};
    int fb_light_count = 0;

    if (vfx_telem_.in_gameplay && (settings_.vfx_screen_shake || settings_.vfx_dynamic_lighting)) {
        int hot_total = 0;
        constexpr int kPlayLines = 160;
        // Divide playfield into 8x4 coarse cells to find up to 2 hottest explosion clusters
        int cell_hot[32] = {};
        float cell_sx[32] = {};
        float cell_sy[32] = {};
        for (int y = 0; y < kPlayLines; y += 4) {
            const int cy = (y * 4) / kPlayLines;
            const std::size_t row_off = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
            for (int x = 0; x < width; x += 8) {
                const uint32_t px = pixels[row_off + static_cast<std::size_t>(x)];
                const uint8_t r = static_cast<uint8_t>(px & 0xffu);
                const uint8_t g = static_cast<uint8_t>((px >> 8) & 0xffu);
                const uint8_t b = static_cast<uint8_t>((px >> 16) & 0xffu);
                if (r > 205 && g > 85 && b < 95 && (r - b) > 130) {
                    ++hot_total;
                    const int cx = (x * 8) / width;
                    const int ci = cy * 8 + cx;
                    ++cell_hot[ci];
                    cell_sx[ci] += static_cast<float>(x) / static_cast<float>(width);
                    cell_sy[ci] += static_cast<float>(y) / static_cast<float>(height);
                }
            }
        }
        const float ratio = static_cast<float>(hot_total) / static_cast<float>((width / 8) * (kPlayLines / 4));
        if (settings_.vfx_screen_shake && (ratio - prev_hot_ratio_ > 0.008f)) {
            shake_energy_ = std::min(1.0f, shake_energy_ + 0.55f * std::clamp(settings_.vfx_intensity, 0.25f, 1.50f));
        }
        prev_hot_ratio_ = ratio;

        if (settings_.vfx_dynamic_lighting) {
            for (int k = 0; k < 2; ++k) {
                int best_ci = -1;
                int best_cnt = 4; // minimum hot pixels in cell to cast a dynamic light
                for (int ci = 0; ci < 32; ++ci) {
                    if (cell_hot[ci] > best_cnt) {
                        best_cnt = cell_hot[ci];
                        best_ci = ci;
                    }
                }
                if (best_ci < 0) break;
                fb_lights[fb_light_count].u = cell_sx[best_ci] / static_cast<float>(best_cnt);
                fb_lights[fb_light_count].v = cell_sy[best_ci] / static_cast<float>(best_cnt);
                fb_lights[fb_light_count].strength = std::clamp(static_cast<float>(best_cnt) / 18.0f, 0.35f, 1.0f);
                ++fb_light_count;
                cell_hot[best_ci] = 0;
            }
        }
    } else if (!settings_.vfx_screen_shake) {
        shake_energy_ = 0.0f;
        prev_hot_ratio_ = 0.0f;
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
    auto set_3f = [&](const char* n, float a, float b, float c) {
        if (!g_gl.Uniform3f) return;
        const GLint loc = g_gl.GetUniformLocation(active_prog, n);
        if (loc >= 0) g_gl.Uniform3f(loc, a, b, c);
    };
    auto set_4f = [&](const char* n, float a, float b, float c, float d) {
        if (!g_gl.Uniform4f) return;
        const GLint loc = g_gl.GetUniformLocation(active_prog, n);
        if (loc >= 0) g_gl.Uniform4f(loc, a, b, c, d);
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
    set_i("u_in_gameplay", vfx_telem_.in_gameplay ? 1 : 0);
    set_i("u_vfx_lighting", settings_.vfx_dynamic_lighting ? 1 : 0);
    set_i("u_vfx_atmosphere", settings_.vfx_atmosphere ? 1 : 0);
    set_f("u_vfx_intensity", std::clamp(settings_.vfx_intensity, 0.25f, 1.50f));
    set_f("u_cam_x", static_cast<float>(vfx_telem_.cam_x));
    set_f("u_cam_y", static_cast<float>(vfx_telem_.cam_y));
    set_f("u_damage_flash", damage_flash_);

    // Pack up to 8 live GPU 2D point lights (telemetry lights first, then hot-pixel fallback lights)
    int light_count = 0;
    if (vfx_telem_.in_gameplay && settings_.vfx_dynamic_lighting) {
        const float zoom_div = (vfx_telem_.zoom_shift != 0) ? static_cast<float>(1 << vfx_telem_.zoom_shift) : 1.0f;
        for (const auto& l : vfx_lights_) {
            if (light_count >= 8) break;
            const float u = ((l.wx - static_cast<float>(vfx_telem_.cam_x)) / zoom_div) / 320.0f;
            const float v = ((static_cast<float>(vfx_telem_.cam_y) - l.wy) / zoom_div) / 200.0f;
            if (u < -0.35f || u > 1.35f || v < -0.35f || v > 1.0f) continue;
            const float fade = std::clamp(1.0f - (l.age / std::max(l.life, 0.01f)), 0.0f, 1.0f);
            const std::string p_name = "u_light_pos[" + std::to_string(light_count) + "]";
            const std::string c_name = "u_light_col[" + std::to_string(light_count) + "]";
            set_4f(p_name.c_str(), u, v, l.radius, l.intensity * fade * fade);
            set_3f(c_name.c_str(), l.r, l.g, l.b);
            ++light_count;
        }
        for (int i = 0; i < fb_light_count && light_count < 8; ++i) {
            const std::string p_name = "u_light_pos[" + std::to_string(light_count) + "]";
            const std::string c_name = "u_light_col[" + std::to_string(light_count) + "]";
            set_4f(p_name.c_str(), fb_lights[i].u, fb_lights[i].v, 0.24f, fb_lights[i].strength * 0.85f);
            set_3f(c_name.c_str(), 1.0f, 0.54f, 0.14f);
            ++light_count;
        }
    }
    set_i("u_light_count", light_count);

    const float sx = shake_energy_ * 0.010f * std::sin(static_cast<float>(frame_counter_) * 1.9f);
    const float sy = shake_energy_ * 0.010f * std::cos(static_cast<float>(frame_counter_) * 2.3f);
    set_2f("u_shake", sx, sy);

    g_gl.BindVertexArray(gl_vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    g_gl.BindVertexArray(0);
    g_gl.UseProgram(0);

    // ImGui HD VFX Particle Layer, HUD Assists & Recomp Menu
    glViewport(0, 0, win_w, win_h);
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    draw_vfx_particles(vx, vy, vw, vh);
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

bool SdlShell::save_viewport_ppm(const std::filesystem::path& out_path) const {
    if (!window_ || !gl_ctx_) return false;
    int win_w = 0, win_h = 0;
    SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(window_), &win_w, &win_h);
    if (win_w <= 0 || win_h <= 0) return false;
    std::vector<uint8_t> rgb(static_cast<std::size_t>(win_w) * static_cast<std::size_t>(win_h) * 3u);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_FRONT);
    glReadPixels(0, 0, win_w, win_h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
    std::ofstream out(out_path, std::ios::binary);
    if (!out) return false;
    out << "P6\n" << win_w << " " << win_h << "\n255\n";
    for (int y = win_h - 1; y >= 0; --y) {
        out.write(reinterpret_cast<const char*>(rgb.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(win_w) * 3u),
                  static_cast<std::streamsize>(win_w * 3));
    }
    return true;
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
