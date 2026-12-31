// SPDX-License-Identifier: GPL-3.0-or-later
// WingsofGlory (a Wings of Fury Recomp) — v0.1
// Native Cross-Platform C++20 BYOF Builder & Launcher (SDL3 + OpenGL 3.3 + Dear ImGui)
//
// Zero copyrighted game data or pre-compiled game code is bundled. Users supply
// their own legally obtained Amiga copy (ADF, WHDLoad Disk.1, ZIP, LHA, or extracted
// Wings_of_Fury folder) to verify, extract, statically lift, build, and launch locally.

#include "assets/asset_exporter.hpp"
#include "assets/checksums.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr const char* kVersion = "0.1";

struct DepLink {
    const char* name;
    const char* url;
    const char* desc;
};

constexpr DepLink kDepLinks[] = {
    {"CMake 3.20+", "https://cmake.org/download/", "Cross-platform C++ build generator"},
    {"Git", "https://git-scm.com/downloads", "Fetches open-source SDL3, Dear ImGui, and stb"},
    {"Visual Studio Build Tools (Windows)", "https://visualstudio.microsoft.com/visual-cpp-build-tools/", "Free MSVC C++20 compiler (Desktop C++ workload)"},
    {"Xcode Command Line Tools (macOS)", "https://developer.apple.com/xcode/resources/", "Run: xcode-select --install"},
    {"7-Zip (Optional, for .lha)", "https://www.7-zip.org/download.html", "Optional extractor for WHDLoad .lha archives"},
    {"Homebrew (macOS)", "https://brew.sh/", "Optional one-click installer for CMake & Git"},
};

struct DepStatus {
    std::string name;
    bool ok = false;
    bool required = true;
    std::string detail;
};

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

fs::path detect_repo_root(const char* argv0) {
    std::error_code ec;
    fs::path start;
    if (const char* base = SDL_GetBasePath()) {
        start = fs::path(base);
    } else if (argv0 && argv0[0] != '\0') {
        start = fs::weakly_canonical(fs::path(argv0), ec).parent_path();
    } else {
        start = fs::current_path(ec);
    }
    fs::path cur = start;
    for (int depth = 0; depth < 5 && !cur.empty(); ++depth) {
        if (fs::is_regular_file(cur / "CMakeLists.txt", ec) || fs::is_directory(cur / "tools_bin", ec)) {
            return cur;
        }
        if (cur == cur.parent_path()) break;
        cur = cur.parent_path();
    }
    return start;
}

std::string get_env_str(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

std::string find_in_path(const std::string& exe_name) {
    const std::string path_env = get_env_str("PATH");
    if (path_env.empty()) return {};
#ifdef _WIN32
    constexpr char kSep = ';';
    const std::vector<std::string> exts = {"", ".exe", ".cmd", ".bat"};
#else
    constexpr char kSep = ':';
    const std::vector<std::string> exts = {""};
#endif
    std::size_t pos = 0;
    std::error_code ec;
    while (pos <= path_env.size()) {
        const std::size_t next = path_env.find(kSep, pos);
        const std::string dir = (next == std::string::npos) ? path_env.substr(pos) : path_env.substr(pos, next - pos);
        if (!dir.empty()) {
            for (const auto& ext : exts) {
                const fs::path cand = fs::path(dir) / (exe_name + ext);
                if (fs::is_regular_file(cand, ec)) {
#ifndef _WIN32
                    if (::access(cand.c_str(), X_OK) != 0) continue;
#endif
                    return cand.string();
                }
            }
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return {};
}

#ifdef _WIN32
std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring quote_win_arg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return arg;
    }
    std::wstring out = L"\"";
    for (auto it = arg.begin(); ; ++it) {
        std::size_t num_bs = 0;
        while (it != arg.end() && *it == L'\\') { ++it; ++num_bs; }
        if (it == arg.end()) {
            out.append(num_bs * 2, L'\\');
            break;
        } else if (*it == L'"') {
            out.append(num_bs * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(num_bs, L'\\');
            out.push_back(*it);
        }
    }
    out.push_back(L'"');
    return out;
}
#endif

int run_process_logged(const std::vector<std::string>& args,
                       const fs::path& cwd,
                       std::atomic<bool>& cancel_flag,
                       const std::function<void(const std::string&)>& on_line) {
    if (args.empty()) return -1;

    std::ostringstream cmd_disp;
    cmd_disp << "$ ";
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i > 0) cmd_disp << ' ';
        cmd_disp << args[i];
    }
    on_line(cmd_disp.str());

#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        on_line("Error: CreatePipe failed.");
        return -1;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmdline;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i > 0) cmdline.push_back(L' ');
        cmdline += quote_win_arg(utf8_to_wide(args[i]));
    }
    std::wstring wcwd = cwd.wstring();

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(
        nullptr,
        cmdline.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        wcwd.empty() ? nullptr : wcwd.c_str(),
        &si,
        &pi
    );
    CloseHandle(write_pipe);

    if (!ok) {
        CloseHandle(read_pipe);
        on_line("Error: could not start process: " + args[0]);
        return -1;
    }

    std::string pending;
    char buf[1024];
    while (true) {
        DWORD avail = 0;
        if (!PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail > 0) {
            DWORD got = 0;
            const DWORD want = (avail < sizeof(buf)) ? avail : static_cast<DWORD>(sizeof(buf));
            if (!ReadFile(read_pipe, buf, want, &got, nullptr) || got == 0) break;
            pending.append(buf, got);
            std::size_t nl = 0;
            while ((nl = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, nl);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                on_line(line);
                pending.erase(0, nl + 1);
            }
        } else {
            if (cancel_flag.load()) {
                TerminateProcess(pi.hProcess, 1);
                break;
            }
            if (WaitForSingleObject(pi.hProcess, 25) == WAIT_OBJECT_0) {
                // Drain remaining bytes
                DWORD got = 0;
                while (PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    const DWORD want = (avail < sizeof(buf)) ? avail : static_cast<DWORD>(sizeof(buf));
                    if (!ReadFile(read_pipe, buf, want, &got, nullptr) || got == 0) break;
                    pending.append(buf, got);
                }
                break;
            }
        }
    }
    if (!pending.empty()) {
        if (pending.back() == '\r') pending.pop_back();
        on_line(pending);
    }

    WaitForSingleObject(pi.hProcess, 5000);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(read_pipe);
    return static_cast<int>(exit_code);
#else
    int pfd[2] = {-1, -1};
    if (::pipe(pfd) != 0) {
        on_line("Error: pipe() failed.");
        return -1;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pfd[0]);
        ::close(pfd[1]);
        on_line("Error: fork() failed.");
        return -1;
    }
    if (pid == 0) {
        ::close(pfd[0]);
        ::dup2(pfd[1], STDOUT_FILENO);
        ::dup2(pfd[1], STDERR_FILENO);
        ::close(pfd[1]);
        if (!cwd.empty()) {
            if (::chdir(cwd.c_str()) != 0) _exit(127);
        }
        std::vector<char*> argv_c;
        argv_c.reserve(args.size() + 1);
        for (const auto& a : args) argv_c.push_back(const_cast<char*>(a.c_str()));
        argv_c.push_back(nullptr);
        ::execvp(argv_c[0], argv_c.data());
        _exit(127);
    }

    ::close(pfd[1]);
    ::fcntl(pfd[0], F_SETFL, O_NONBLOCK);
    std::string pending;
    char buf[1024];
    bool eof = false;
    while (!eof) {
        if (cancel_flag.load()) {
            ::kill(pid, SIGTERM);
            break;
        }
        struct pollfd fds{};
        fds.fd = pfd[0];
        fds.events = POLLIN;
        const int pr = ::poll(&fds, 1, 40);
        if (pr > 0) {
            const ssize_t n = ::read(pfd[0], buf, sizeof(buf));
            if (n > 0) {
                pending.append(buf, static_cast<std::size_t>(n));
                std::size_t nl = 0;
                while ((nl = pending.find('\n')) != std::string::npos) {
                    std::string line = pending.substr(0, nl);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    on_line(line);
                    pending.erase(0, nl + 1);
                }
            } else if (n == 0) {
                eof = true;
            }
        }
    }
    if (!pending.empty()) {
        if (pending.back() == '\r') pending.pop_back();
        on_line(pending);
    }
    ::close(pfd[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
#endif
}

bool launch_detached(const fs::path& exe, const fs::path& cwd) {
#ifdef _WIN32
    std::wstring cmdline = quote_win_arg(exe.wstring());
    std::wstring wcwd = cwd.wstring();
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        wcwd.empty() ? nullptr : wcwd.c_str(), &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
#else
    const pid_t pid = ::fork();
    if (pid < 0) return false;
    if (pid == 0) {
        if (!cwd.empty()) {
            if (::chdir(cwd.c_str()) != 0) _exit(127);
        }
        std::string s = exe.string();
        char* argv_c[2] = {s.data(), nullptr};
        ::execv(s.c_str(), argv_c);
        _exit(127);
    }
    return true;
#endif
}

void open_folder_in_os(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", dir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    const pid_t pid = ::fork();
    if (pid == 0) {
        std::string s = dir.string();
        char* argv_c[3] = {const_cast<char*>("open"), s.data(), nullptr};
        ::execvp("open", argv_c);
        _exit(127);
    }
#else
    const pid_t pid = ::fork();
    if (pid == 0) {
        std::string s = dir.string();
        char* argv_c[3] = {const_cast<char*>("xdg-open"), s.data(), nullptr};
        ::execvp("xdg-open", argv_c);
        _exit(127);
    }
#endif
}

bool find_msvc_installed() {
#ifdef _WIN32
    if (!find_in_path("cl").empty()) return true;
    std::error_code ec;
    const std::string pf86 = get_env_str("ProgramFiles(x86)");
    const fs::path vswhere = fs::path(pf86.empty() ? "C:\\Program Files (x86)" : pf86) /
                             "Microsoft Visual Studio" / "Installer" / "vswhere.exe";
    if (!fs::is_regular_file(vswhere, ec)) return false;
    std::atomic<bool> cancel{false};
    std::string found_path;
    const int rc = run_process_logged(
        {vswhere.string(), "-latest", "-products", "*",
         "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
         "-property", "installationPath"},
        {}, cancel,
        [&](const std::string& line) {
            if (!line.empty() && line[0] != '$') found_path = line;
        });
    return rc == 0 && !found_path.empty();
#else
    return false;
#endif
}

std::pair<std::string, std::string> find_lha_tool() {
    for (const char* tool : {"7z", "7zz", "lha", "unar"}) {
        const std::string p = find_in_path(tool);
        if (!p.empty()) return {p, tool};
    }
#ifdef _WIN32
    std::error_code ec;
    for (const char* p : {"C:\\Program Files\\7-Zip\\7z.exe", "C:\\Program Files (x86)\\7-Zip\\7z.exe"}) {
        if (fs::is_regular_file(p, ec)) return {p, "7z"};
    }
#endif
    return {{}, {}};
}

std::vector<DepStatus> check_dependencies() {
    std::vector<DepStatus> out;

    const std::string cmake_p = find_in_path("cmake");
    out.push_back({"CMake 3.20+", !cmake_p.empty(), true, cmake_p.empty() ? "Not found" : cmake_p});

    const std::string git_p = find_in_path("git");
    out.push_back({"Git", !git_p.empty(), true, git_p.empty() ? "Not found" : git_p});

#ifdef _WIN32
    const bool msvc_ok = find_msvc_installed();
    out.push_back({"MSVC C++20", msvc_ok, true, msvc_ok ? "Visual Studio C++ Tools found" : "Install VS Build Tools"});
#elif defined(__APPLE__)
    const std::string clang_p = find_in_path("clang++");
    out.push_back({"Xcode Clang++", !clang_p.empty(), true, clang_p.empty() ? "Run: xcode-select --install" : clang_p});
#else
    std::string cxx_p = find_in_path("g++");
    if (cxx_p.empty()) cxx_p = find_in_path("clang++");
    out.push_back({"GCC / Clang C++20", !cxx_p.empty(), true, cxx_p.empty() ? "Install g++ or clang++" : cxx_p});
#endif

    const auto [lha_p, lha_tool] = find_lha_tool();
    out.push_back({"LHA Extractor (opt.)", !lha_p.empty(), false,
                   lha_p.empty() ? "Optional (for .lha only)" : (lha_tool + " found")});
    return out;
}

bool has_extracted_assets(const fs::path& root) {
    std::error_code ec;
    const fs::path game_dir = root / "extracted" / "Wings_of_Fury";
    if (!fs::is_directory(game_dir, ec)) return false;
    for (const auto& entry : fs::directory_iterator(game_dir, ec)) {
        if (entry.is_regular_file(ec) && to_lower(entry.path().filename().string()) == "wings") {
            return true;
        }
    }
    return false;
}

fs::path find_built_exe(const fs::path& root, const std::string& name) {
#ifdef _WIN32
    const std::string ext = ".exe";
#else
    const std::string ext;
#endif
    std::vector<fs::path> cands;
    if (name == "wings_recomp") {
        cands.push_back(root / (name + ext));
    } else {
        cands.push_back(root / "tools_bin" / (name + ext));
    }
    cands.push_back(root / "build" / "Release" / (name + ext));
    cands.push_back(root / "build" / (name + ext));
    cands.push_back(root / "build" / "default" / (name + ext));
    cands.push_back(root / "build" / "msvc" / "Release" / (name + ext));

    std::error_code ec;
    for (const auto& c : cands) {
        if (fs::is_regular_file(c, ec)) return c;
    }
    return {};
}

fs::path stage_root_executable(const fs::path& root) {
#ifdef _WIN32
    const std::string ext = ".exe";
#else
    const std::string ext;
#endif
    const fs::path root_exe = root / ("wings_recomp" + ext);
    const std::vector<fs::path> build_cands = {
        root / "build" / "Release" / ("wings_recomp" + ext),
        root / "build" / ("wings_recomp" + ext),
        root / "build" / "default" / ("wings_recomp" + ext),
        root / "build" / "msvc" / "Release" / ("wings_recomp" + ext),
    };
    std::error_code ec;
    fs::path newest;
    fs::file_time_type newest_t{};
    for (const auto& c : build_cands) {
        if (!fs::is_regular_file(c, ec)) continue;
        const auto t = fs::last_write_time(c, ec);
        if (newest.empty() || t > newest_t) {
            newest = c;
            newest_t = t;
        }
    }
    if (!newest.empty()) {
        bool need_copy = !fs::is_regular_file(root_exe, ec);
        if (!need_copy) {
            need_copy = (fs::last_write_time(newest, ec) > fs::last_write_time(root_exe, ec)) ||
                        (fs::file_size(newest, ec) != fs::file_size(root_exe, ec));
        }
        if (need_copy) {
            fs::copy_file(newest, root_exe, fs::copy_options::overwrite_existing, ec);
#ifndef _WIN32
            if (!ec) ::chmod(root_exe.c_str(), 0755);
#endif
        }
        return fs::is_regular_file(root_exe, ec) ? root_exe : newest;
    }
    return fs::is_regular_file(root_exe, ec) ? root_exe : fs::path{};
}

fs::path find_ci_child(const fs::path& dir, const std::string& name_lower) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.is_regular_file(ec) && to_lower(entry.path().filename().string()) == name_lower) {
            return entry.path();
        }
    }
    return {};
}

struct PickerInbox {
    std::mutex mtx;
    std::string pending_path;
};

void SDLCALL on_dialog_path_chosen(void* userdata, const char* const* filelist, int /*filter*/) {
    if (!filelist || !filelist[0]) return;
    auto* inbox = static_cast<PickerInbox*>(userdata);
    std::lock_guard<std::mutex> lk(inbox->mtx);
    inbox->pending_path = filelist[0];
}

struct LauncherState {
    fs::path repo_root;
    std::vector<DepStatus> deps;

    fs::path selected_asset;
    std::string asset_status = "No disk selected yet. See CHECKSUMS.md for verified releases.";
    ImVec4 asset_status_col = ImVec4(0.39f, 0.45f, 0.55f, 1.0f);

    std::mutex ui_mtx;
    std::vector<std::string> log_lines;
    std::string step_status = "Ready.";
    float progress = 0.0f;
    bool busy = false;
    bool log_visible = false;
    bool scroll_log_bottom = false;
    bool show_dep_modal = false;
    bool show_install_confirm = false;
    std::string install_confirm_msg;
    std::vector<std::string> install_cmd;
    std::string info_popup_title;
    std::string info_popup_msg;
    bool show_info_popup = false;

    std::atomic<bool> cancel_flag{false};
    std::thread worker;
    PickerInbox picker;

    void append_log(const std::string& line) {
        std::lock_guard<std::mutex> lk(ui_mtx);
        if (log_lines.size() > 4000) log_lines.erase(log_lines.begin(), log_lines.begin() + 1000);
        log_lines.push_back(line);
        scroll_log_bottom = true;
    }

    void set_progress(float p, const std::string& msg) {
        std::lock_guard<std::mutex> lk(ui_mtx);
        progress = p;
        step_status = msg;
    }

    void finish_worker(float p, const std::string& msg) {
        std::lock_guard<std::mutex> lk(ui_mtx);
        progress = p;
        step_status = msg;
        busy = false;
    }

    bool is_busy() {
        std::lock_guard<std::mutex> lk(ui_mtx);
        return busy;
    }

    bool is_game_built(fs::path& out_exe) const {
        out_exe = find_built_exe(repo_root, "wings_recomp");
        return !out_exe.empty() && has_extracted_assets(repo_root);
    }

    void select_asset(const fs::path& p) {
        std::error_code ec;
        if (!fs::exists(p, ec)) return;
        selected_asset = p;
        if (fs::is_directory(p, ec)) {
            asset_status = "Selected folder: " + p.string();
            asset_status_col = ImVec4(0.49f, 0.95f, 0.83f, 1.0f);
            return;
        }
        std::ifstream in(p, std::ios::binary | std::ios::ate);
        if (!in) {
            asset_status = "Cannot read file: " + p.filename().string();
            asset_status_col = ImVec4(0.97f, 0.44f, 0.44f, 1.0f);
            return;
        }
        const auto sz = in.tellg();
        if (sz <= 0 || sz > 64 * 1024 * 1024) {
            asset_status = "Selected: " + p.filename().string();
            asset_status_col = ImVec4(0.98f, 0.75f, 0.14f, 1.0f);
            return;
        }
        std::vector<uint8_t> raw(static_cast<std::size_t>(sz));
        in.seekg(0);
        in.read(reinterpret_cast<char*>(raw.data()), sz);
        const auto ver = wof::assets::verify_buffer(raw);
        if (ver.matched && ver.known.has_value()) {
            asset_status = "Verified (" + std::string(ver.known->label) + ")  -  " + p.filename().string();
            asset_status_col = ImVec4(0.20f, 0.83f, 0.60f, 1.0f);
        } else {
            asset_status = "Selected: " + p.filename().string() + " (SHA-256: " +
                           ver.actual_sha256.substr(0, 16) + "... - custom/unlisted release)";
            asset_status_col = ImVec4(0.98f, 0.75f, 0.14f, 1.0f);
        }
    }

    void join_worker_if_done() {
        if (worker.joinable() && !is_busy()) {
            worker.join();
        }
    }

    bool resolve_source(const fs::path& source, const fs::path& tmp_dir,
                        fs::path& out_adf, fs::path& out_folder) {
        std::error_code ec;
        if (fs::is_directory(source, ec)) {
            if (!find_ci_child(source / "Wings_of_Fury", "wings").empty()) {
                out_folder = source / "Wings_of_Fury";
                return true;
            }
            if (!find_ci_child(source, "wings").empty()) {
                out_folder = source;
                return true;
            }
            for (const auto& entry : fs::recursive_directory_iterator(source, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                const std::string ext = to_lower(entry.path().extension().string());
                const std::string fn = to_lower(entry.path().filename().string());
                if (ext == ".adf" || fn == "disk.1") {
                    out_adf = entry.path();
                    return true;
                }
            }
            return false;
        }

        const std::string fn_low = to_lower(source.filename().string());
        if (fn_low.size() >= 4 && fn_low.ends_with(".zip")) {
            auto log_cb = [this](const std::string& l) { append_log(l); };
            int rc = -1;
#ifdef _WIN32
            if (!find_in_path("tar").empty()) {
                rc = run_process_logged({"tar", "-xf", source.string(), "-C", tmp_dir.string()},
                                        repo_root, cancel_flag, log_cb);
            }
            if (rc != 0) {
                const std::string ps = !find_in_path("pwsh").empty() ? "pwsh" : "powershell";
                const std::string cmd = "Expand-Archive -LiteralPath '" + source.string() +
                                        "' -DestinationPath '" + tmp_dir.string() + "' -Force";
                rc = run_process_logged({ps, "-NoProfile", "-Command", cmd},
                                        repo_root, cancel_flag, log_cb);
            }
#else
            if (!find_in_path("unzip").empty()) {
                rc = run_process_logged({"unzip", "-oq", source.string(), "-d", tmp_dir.string()},
                                        repo_root, cancel_flag, log_cb);
            } else if (!find_in_path("tar").empty()) {
                rc = run_process_logged({"tar", "-xf", source.string(), "-C", tmp_dir.string()},
                                        repo_root, cancel_flag, log_cb);
            }
#endif
            if (rc != 0) {
                append_log("Error: failed to unpack ZIP archive.");
                return false;
            }
            return resolve_source(tmp_dir, tmp_dir, out_adf, out_folder);
        }

        if (fn_low.size() >= 4 && fn_low.ends_with(".lha")) {
            const auto [tool_path, tool_name] = find_lha_tool();
            if (tool_path.empty()) {
                append_log("Error: LHA archive requires 7-Zip (7z), lha, or unar. See Download Links.");
                return false;
            }
            auto log_cb = [this](const std::string& l) { append_log(l); };
            int rc = -1;
            if (tool_name == "7z" || tool_name == "7zz") {
                rc = run_process_logged({tool_path, "x", "-y", "-o" + tmp_dir.string(), source.string()},
                                        repo_root, cancel_flag, log_cb);
            } else if (tool_name == "unar") {
                rc = run_process_logged({tool_path, "-f", "-o", tmp_dir.string(), source.string()},
                                        repo_root, cancel_flag, log_cb);
            } else {
                rc = run_process_logged({tool_path, "xw=" + tmp_dir.string(), source.string()},
                                        repo_root, cancel_flag, log_cb);
            }
            if (rc != 0) {
                append_log("Error: failed to unpack LHA archive.");
                return false;
            }
            return resolve_source(tmp_dir, tmp_dir, out_adf, out_folder);
        }

        out_adf = source;
        return true;
    }

    void start_build_pipeline(const fs::path& source) {
        join_worker_if_done();
        {
            std::lock_guard<std::mutex> lk(ui_mtx);
            busy = true;
            log_visible = true;
            progress = 0.05f;
            step_status = "[1/4] Preparing Amiga asset...";
        }
        cancel_flag.store(false);

        worker = std::thread([this, source]() {
            auto log_cb = [this](const std::string& l) { append_log(l); };
            std::error_code ec;
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            const fs::path tmp_dir = fs::temp_directory_path(ec) / ("wof_setup_" + std::to_string(stamp));
            fs::create_directories(tmp_dir, ec);

            auto cleanup = [&]() { fs::remove_all(tmp_dir, ec); };

            std::vector<std::string> cfg_cmd = {"cmake", "-B", "build"};
#ifndef _WIN32
            cfg_cmd.push_back("-DCMAKE_BUILD_TYPE=Release");
#endif
            const unsigned int hw = std::thread::hardware_concurrency();
            const std::string jobs = std::to_string(hw > 0 ? hw : 4u);

            fs::path extract_exe = find_built_exe(repo_root, "wof_extract");
            fs::path recomp_exe  = find_built_exe(repo_root, "m68k_recomp");

            if (!extract_exe.empty() && !recomp_exe.empty()) {
                set_progress(0.25f, "[1/4] Using pre-built local extractor & MC68000 lifter...");
                append_log("Using pre-built tools: " + extract_exe.filename().string() + ", " +
                           recomp_exe.filename().string());
            } else {
                set_progress(0.10f, "[1/4] Building local extractor & MC68000 lifter...");
                if (run_process_logged(cfg_cmd, repo_root, cancel_flag, log_cb) != 0 || cancel_flag.load()) {
                    cleanup();
                    finish_worker(0.0f, "CMake configure failed - check Log.");
                    return;
                }
                if (run_process_logged({"cmake", "--build", "build", "--config", "Release",
                                        "--target", "wof_extract", "m68k_recomp", "-j", jobs},
                                       repo_root, cancel_flag, log_cb) != 0 || cancel_flag.load()) {
                    cleanup();
                    finish_worker(0.0f, "Building tools failed - check Log.");
                    return;
                }
                extract_exe = find_built_exe(repo_root, "wof_extract");
                recomp_exe  = find_built_exe(repo_root, "m68k_recomp");
                if (extract_exe.empty() || recomp_exe.empty()) {
                    cleanup();
                    finish_worker(0.0f, "Could not locate built tools in build/.");
                    return;
                }
            }

            set_progress(0.35f, "[2/4] Verifying & extracting Amiga assets locally...");
            fs::path adf_path, folder_path;
            if (!resolve_source(source, tmp_dir, adf_path, folder_path) || cancel_flag.load()) {
                cleanup();
                finish_worker(0.0f, "Could not find an Amiga ADF, Disk.1, or Wings_of_Fury folder inside selection.");
                return;
            }

            fs::create_directories(repo_root / "generated", ec);

            if (!adf_path.empty()) {
                (void)run_process_logged({extract_exe.string(), "--verify", adf_path.string()},
                                         repo_root, cancel_flag, log_cb);
                if (run_process_logged({extract_exe.string(), "--extract", adf_path.string(), "extracted"},
                                       repo_root, cancel_flag, log_cb) != 0 || cancel_flag.load()) {
                    cleanup();
                    finish_worker(0.0f, "Asset extraction failed - check Log.");
                    return;
                }

                set_progress(0.55f, "[3/4] Statically lifting MC68000 -> C++20...");
                const std::vector<std::vector<std::string>> lift_jobs = {
                    {recomp_exe.string(), "--adf", adf_path.string(), "--out", "generated/wings_recomp.cpp", "--module", "wings"},
                    {recomp_exe.string(), "--adf", adf_path.string(), "--out", "generated/songplay_recomp.cpp", "--module", "songplay",
                     "--code-base", "0x00280010", "--data-base", "0x00290000"},
                    {recomp_exe.string(), "--adf", adf_path.string(), "--out", "generated/wofsongs_recomp.cpp", "--module", "wofsongs",
                     "--code-base", "0x002A0010", "--data-base", "0x002B0000"},
                };
                for (const auto& cmd : lift_jobs) {
                    if (run_process_logged(cmd, repo_root, cancel_flag, log_cb) != 0 || cancel_flag.load()) {
                        cleanup();
                        finish_worker(0.0f, "MC68000 lifting failed - check Log.");
                        return;
                    }
                }
            } else if (!folder_path.empty()) {
                const fs::path dst_game = repo_root / "extracted" / "Wings_of_Fury";
                if (fs::weakly_canonical(dst_game, ec) != fs::weakly_canonical(folder_path, ec)) {
                    fs::remove_all(dst_game, ec);
                    fs::create_directories(dst_game.parent_path(), ec);
                    fs::copy(folder_path, dst_game, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                }
                set_progress(0.55f, "[3/4] Statically lifting MC68000 binaries from folder...");
                const fs::path wings_bin = find_ci_child(dst_game, "wings");
                if (wings_bin.empty()) {
                    cleanup();
                    finish_worker(0.0f, "Could not find 'wings' executable inside folder.");
                    return;
                }
                if (run_process_logged({recomp_exe.string(), "--hunk", wings_bin.string(),
                                        "--out", "generated/wings_recomp.cpp", "--module", "wings"},
                                       repo_root, cancel_flag, log_cb) != 0 || cancel_flag.load()) {
                    cleanup();
                    finish_worker(0.0f, "Lifting wings binary failed.");
                    return;
                }
                const fs::path sp_bin = find_ci_child(dst_game, "songplay");
                const fs::path ws_bin = find_ci_child(dst_game, "wofsongs");
                if (!sp_bin.empty() && !ws_bin.empty()) {
                    (void)run_process_logged({recomp_exe.string(), "--hunk", sp_bin.string(),
                                              "--out", "generated/songplay_recomp.cpp", "--module", "songplay",
                                              "--code-base", "0x00280010", "--data-base", "0x00290000"},
                                             repo_root, cancel_flag, log_cb);
                    (void)run_process_logged({recomp_exe.string(), "--hunk", ws_bin.string(),
                                              "--out", "generated/wofsongs_recomp.cpp", "--module", "wofsongs",
                                              "--code-base", "0x002A0010", "--data-base", "0x002B0000"},
                                             repo_root, cancel_flag, log_cb);
                }
            }

            set_progress(0.75f, "[4/4] Compiling native wings_recomp (SDL3 + OpenGL 3.3 + Dear ImGui)...");
            if (run_process_logged(cfg_cmd, repo_root, cancel_flag, log_cb) != 0 || cancel_flag.load()) {
                cleanup();
                finish_worker(0.0f, "CMake reconfigure failed - check Log.");
                return;
            }
            if (run_process_logged({"cmake", "--build", "build", "--config", "Release",
                                    "--target", "wings_recomp", "-j", jobs},
                                   repo_root, cancel_flag, log_cb) != 0 || cancel_flag.load()) {
                cleanup();
                finish_worker(0.0f, "Native build failed - check Log.");
                return;
            }

            cleanup();
            fs::path wings_exe = stage_root_executable(repo_root);
            if (wings_exe.empty()) wings_exe = find_built_exe(repo_root, "wings_recomp");

            {
                std::lock_guard<std::mutex> lk(ui_mtx);
                selected_asset.clear();
            }
            if (!wings_exe.empty()) {
                append_log("Launching " + wings_exe.string() + "...");
                launch_detached(wings_exe, repo_root);
                finish_worker(1.0f, "Build complete! Launched " + wings_exe.filename().string() +
                                    " - Press F1 / Tab in-game for the Recomp Menu.");
            } else {
                finish_worker(1.0f, "Build complete!");
            }
        });
    }

    void start_export_pngs() {
        std::error_code ec;
        fs::path src;
        if (fs::is_directory(repo_root / "extracted" / "Wings_of_Fury" / "shapes", ec)) {
            src = repo_root / "extracted" / "Wings_of_Fury";
        } else if (!selected_asset.empty() && fs::is_regular_file(selected_asset, ec)) {
            src = selected_asset;
        }
        if (src.empty()) {
            info_popup_title = "Export Editable PNGs & WAVs";
            info_popup_msg = "Select an Amiga disk or build once first so extracted assets are available.";
            show_info_popup = true;
            return;
        }

        join_worker_if_done();
        {
            std::lock_guard<std::mutex> lk(ui_mtx);
            busy = true;
            log_visible = true;
            progress = 0.25f;
            step_status = "Exporting all screens, 1,049 sprites, and WAVs...";
        }
        cancel_flag.store(false);
        const fs::path out_dir = repo_root / "overrides_dump";

        worker = std::thread([this, src, out_dir]() {
            append_log("Exporting editable PNGs & WAVs from " + src.string() + " -> " + out_dir.string());
            const auto res = wof::assets::export_assets_to_png(src, out_dir);
            if (res.ok) {
                std::ostringstream oss;
                oss << "Exported " << res.screens_exported << " screens, " << res.sprites_exported
                    << " sprites (" << res.banks_exported << " banks), and " << res.sounds_exported
                    << " WAVs to overrides_dump/!";
                append_log(oss.str());
                open_folder_in_os(out_dir);
                finish_worker(1.0f, oss.str());
            } else {
                append_log("Export failed: " + res.error);
                finish_worker(0.0f, "PNG/WAV export failed - check Log.");
            }
        });
    }

    void start_install_deps(const std::vector<std::string>& cmd) {
        join_worker_if_done();
        {
            std::lock_guard<std::mutex> lk(ui_mtx);
            busy = true;
            log_visible = true;
            progress = 0.15f;
            step_status = "Installing missing dependencies...";
        }
        cancel_flag.store(false);

        worker = std::thread([this, cmd]() {
            auto log_cb = [this](const std::string& l) { append_log(l); };
            const int rc = run_process_logged(cmd, repo_root, cancel_flag, log_cb);
            const auto refreshed = check_dependencies();
            {
                std::lock_guard<std::mutex> lk(ui_mtx);
                deps = refreshed;
            }
            if (rc == 0) {
                finish_worker(1.0f, "Dependencies installed. Ready to build!");
            } else {
                finish_worker(0.0f, "Dependency installer exited with errors - check Log or Download Links.");
            }
        });
    }
};

void apply_dark_navy_theme() {
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 0.0f;
    st.ChildRounding = 10.0f;
    st.FrameRounding = 7.0f;
    st.PopupRounding = 8.0f;
    st.ScrollbarRounding = 6.0f;
    st.WindowPadding = ImVec2(0.0f, 0.0f);
    st.FramePadding = ImVec2(14.0f, 9.0f);
    st.ItemSpacing = ImVec2(10.0f, 8.0f);

    auto& c = st.Colors;
    c[ImGuiCol_WindowBg]        = ImVec4(0.043f, 0.067f, 0.125f, 1.0f); // #0b1120
    c[ImGuiCol_ChildBg]         = ImVec4(0.067f, 0.110f, 0.200f, 1.0f); // #111c33
    c[ImGuiCol_PopupBg]         = ImVec4(0.055f, 0.090f, 0.165f, 1.0f);
    c[ImGuiCol_Border]          = ImVec4(0.141f, 0.204f, 0.322f, 1.0f); // #243452
    c[ImGuiCol_Text]            = ImVec4(0.945f, 0.961f, 0.976f, 1.0f); // #f1f5f9
    c[ImGuiCol_TextDisabled]    = ImVec4(0.580f, 0.639f, 0.722f, 1.0f); // #94a3b8
    c[ImGuiCol_FrameBg]         = ImVec4(0.086f, 0.141f, 0.251f, 1.0f); // #162440
    c[ImGuiCol_Button]          = ImVec4(0.086f, 0.141f, 0.251f, 1.0f);
    c[ImGuiCol_ButtonHovered]   = ImVec4(0.141f, 0.204f, 0.322f, 1.0f);
    c[ImGuiCol_ButtonActive]    = ImVec4(0.190f, 0.270f, 0.420f, 1.0f);
    c[ImGuiCol_PlotHistogram]   = ImVec4(0.486f, 0.953f, 0.831f, 1.0f); // #7cf3d4 mint
    c[ImGuiCol_TitleBg]         = ImVec4(0.043f, 0.067f, 0.125f, 1.0f);
    c[ImGuiCol_TitleBgActive]   = ImVec4(0.067f, 0.110f, 0.200f, 1.0f);
}

void draw_centered_text(float avail_w, const char* text, ImVec4 col, float scale = 1.0f) {
    ImGui::SetWindowFontScale(scale);
    const float tw = ImGui::CalcTextSize(text).x;
    const float pad = std::max(0.0f, (avail_w - tw) * 0.5f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
    ImGui::TextColored(col, "%s", text);
    ImGui::SetWindowFontScale(1.0f);
}

} // namespace

int main(int argc, char** argv) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return 1;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    const std::string title = std::string("WingsofGlory (a Wings of Fury Recomp) v") + kVersion;
    SDL_Window* win = SDL_CreateWindow(title.c_str(), 900, 620, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (!win) {
        SDL_Quit();
        return 1;
    }
    SDL_SetWindowMinimumSize(win, 780, 540);

    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) {
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    SDL_GL_MakeCurrent(win, ctx);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    apply_dark_navy_theme();
    ImGui_ImplSDL3_InitForOpenGL(win, ctx);
    ImGui_ImplOpenGL3_Init("#version 330 core");

    LauncherState st;
    st.repo_root = detect_repo_root(argc > 0 ? argv[0] : nullptr);
    stage_root_executable(st.repo_root);
    st.deps = check_dependencies();
    if (argc > 1 && argv[1] && argv[1][0] != '\0') {
        st.select_asset(fs::path(argv[1]));
    }

    auto open_file_picker = [&]() {
        static const SDL_DialogFileFilter filters[] = {
            {"Amiga Disk / Archive", "adf;zip;lha;1"},
            {"All Files", "*"},
        };
        SDL_ShowOpenFileDialog(on_dialog_path_chosen, &st.picker, win, filters, 2, nullptr, false);
    };
    auto open_folder_picker = [&]() {
        SDL_ShowOpenFolderDialog(on_dialog_path_chosen, &st.picker, win, nullptr, false);
    };

    auto trigger_build_or_play = [&]() {
        if (st.is_busy()) return;
        fs::path wings_exe;
        const bool ready = st.is_game_built(wings_exe);
        if (st.selected_asset.empty() && ready) {
            st.append_log("Launching " + wings_exe.string() + "...");
            launch_detached(wings_exe, st.repo_root);
            st.set_progress(1.0f, "Launched " + wings_exe.filename().string() +
                                  " - Press F1 / Tab in-game for the Recomp Menu.");
            return;
        }
        if (st.selected_asset.empty()) {
            open_file_picker();
            return;
        }
        std::string missing;
        for (const auto& d : st.deps) {
            if (d.required && !d.ok) {
                if (!missing.empty()) missing += ", ";
                missing += d.name;
            }
        }
        if (!missing.empty()) {
            st.show_dep_modal = true;
            st.info_popup_title = "Missing Build Dependencies";
            st.info_popup_msg = "Required build tools are missing: " + missing +
                                ".\nUse 'Install Missing Dependencies' or open the Download Links below.";
            st.show_info_popup = true;
            return;
        }
        st.start_build_pipeline(st.selected_asset);
    };

    auto prepare_dep_install = [&]() {
        if (st.is_busy()) return;
#ifdef _WIN32
        if (find_in_path("winget").empty()) {
            st.show_dep_modal = true;
            return;
        }
        const std::string ps = !find_in_path("pwsh").empty() ? "pwsh" : "powershell";
        st.install_cmd = {ps, "-NoProfile", "-ExecutionPolicy", "Bypass",
                          "-File", (st.repo_root / "scripts" / "setup.ps1").string(),
                          "-InstallDepsOnly"};
        st.install_confirm_msg =
            "Run Windows winget installer to install any missing build tools\n"
            "(CMake, Git, Visual Studio C++ Build Tools, 7-Zip)?";
#elif defined(__APPLE__)
        st.install_cmd = {"bash", (st.repo_root / "scripts" / "setup.sh").string(), "--install-deps-only"};
        st.install_confirm_msg =
            "Install missing macOS build tools using Xcode Command Line Tools / Homebrew (cmake, git)?";
#else
        st.install_cmd = {"bash", (st.repo_root / "scripts" / "setup.sh").string(), "--install-deps-only"};
        st.install_confirm_msg =
            "Install missing Linux build dependencies (cmake, git, g++, OpenGL & SDL3 dev libs)\n"
            "using your system package manager?";
#endif
        st.show_install_confirm = true;
    };

    bool running = true;
    while (running) {
        st.join_worker_if_done();

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_DROP_FILE && ev.drop.data && !st.is_busy()) {
                st.select_asset(fs::path(ev.drop.data));
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                if (ev.key.scancode == SDL_SCANCODE_ESCAPE) {
                    if (st.show_dep_modal) st.show_dep_modal = false;
                    else running = false;
                } else if (ev.key.scancode == SDL_SCANCODE_F5 && !st.is_busy()) {
                    trigger_build_or_play();
                } else if (ev.key.scancode == SDL_SCANCODE_RETURN && !st.is_busy() && !st.show_dep_modal) {
                    fs::path exe;
                    if (st.is_game_built(exe) && st.selected_asset.empty()) {
                        trigger_build_or_play();
                    } else if (!st.selected_asset.empty()) {
                        trigger_build_or_play();
                    } else {
                        open_file_picker();
                    }
                }
            }
        }

        // Consume any asynchronous file/folder picker selection
        {
            std::string chosen;
            {
                std::lock_guard<std::mutex> lk(st.picker.mtx);
                if (!st.picker.pending_path.empty()) {
                    chosen = std::move(st.picker.pending_path);
                    st.picker.pending_path.clear();
                }
            }
            if (!chosen.empty() && !st.is_busy()) {
                st.select_asset(fs::path(chosen));
            }
        }

        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(win, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.043f, 0.067f, 0.125f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        // Snapshot thread-shared UI state
        bool busy = false;
        bool log_vis = false;
        bool scroll_log = false;
        float prog = 0.0f;
        std::string step_msg;
        std::vector<DepStatus> deps_copy;
        std::vector<std::string> log_copy;
        {
            std::lock_guard<std::mutex> lk(st.ui_mtx);
            busy = st.busy;
            log_vis = st.log_visible;
            scroll_log = st.scroll_log_bottom;
            st.scroll_log_bottom = false;
            prog = st.progress;
            step_msg = st.step_status;
            deps_copy = st.deps;
            if (log_vis) log_copy = st.log_lines;
        }

        fs::path built_exe;
        const bool ready = st.is_game_built(built_exe);
        const bool ready_idle = ready && st.selected_asset.empty();

        const ImVec4 col_mint(0.486f, 0.953f, 0.831f, 1.0f);
        const ImVec4 col_mint_hov(0.608f, 0.976f, 0.878f, 1.0f);
        const ImVec4 col_mint_txt(0.027f, 0.125f, 0.149f, 1.0f);
        const ImVec4 col_main(0.945f, 0.961f, 0.976f, 1.0f);
        const ImVec4 col_muted(0.580f, 0.639f, 0.722f, 1.0f);
        const ImVec4 col_dim(0.392f, 0.455f, 0.545f, 1.0f);
        const ImVec4 col_ok(0.204f, 0.827f, 0.600f, 1.0f);
        const ImVec4 col_warn(0.984f, 0.749f, 0.141f, 1.0f);
        const ImVec4 col_err(0.973f, 0.443f, 0.443f, 1.0f);

        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(static_cast<float>(w), static_cast<float>(h)));
        ImGui::Begin("##main_launcher", nullptr,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);

        const float pad_x = 32.0f;
        const float content_w = std::max(400.0f, static_cast<float>(w) - pad_x * 2.0f);

        // Header Bar
        ImGui::SetCursorPos(ImVec2(pad_x, 22.0f));
        auto* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(ImVec2(pad_x, 22.0f), ImVec2(pad_x + 5.0f, 50.0f), IM_COL32(124, 243, 212, 255), 2.0f);
        ImGui::SetCursorPos(ImVec2(pad_x + 16.0f, 25.0f));
        ImGui::SetWindowFontScale(1.30f);
        ImGui::TextColored(col_main, "WINGS OF FURY  /  AMIGA 1990");
        ImGui::SetWindowFontScale(1.0f);

        const std::string ver_badge = std::string("WINGSOFGLORY  v") + kVersion;
        const float vbw = ImGui::CalcTextSize(ver_badge.c_str()).x;
        ImGui::SetCursorPos(ImVec2(static_cast<float>(w) - pad_x - vbw, 29.0f));
        ImGui::TextColored(col_mint, "%s", ver_badge.c_str());

        // Compute heights dynamically so Dropzone Card, Dependencies, optional Log, and Footer fit cleanly
        const float footer_h = 44.0f;
        const float dep_h = 74.0f;
        const float log_h = log_vis ? 148.0f : 0.0f;
        const float top_y = 68.0f;
        const float card_h = std::max(240.0f, static_cast<float>(h) - top_y - dep_h - log_h - footer_h - 24.0f);

        // Main Dropzone Card
        ImGui::SetCursorPos(ImVec2(pad_x, top_y));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f, 22.0f));
        ImGui::BeginChild("##drop_card", ImVec2(content_w, card_h), true);
        const float inner_w = ImGui::GetContentRegionAvail().x;

        ImGui::Dummy(ImVec2(0.0f, std::max(2.0f, (card_h - 235.0f) * 0.25f)));
        if (ready_idle) {
            draw_centered_text(inner_w, "Wings of Fury is Ready to Play", col_main, 1.45f);
            ImGui::Spacing();
            const std::string sub1 = "Local native build detected (" + built_exe.filename().string() +
                                     " is ready in the main folder).";
            draw_centered_text(inner_w, sub1.c_str(), col_muted);
            draw_centered_text(inner_w, "Click Play below, launch it directly anytime, or drop/pick a disk to rebuild.", col_muted);
        } else {
            draw_centered_text(inner_w,
                ready ? "Ready to Rebuild Wings of Fury" : "Drop or choose your Amiga disk here",
                col_main, 1.45f);
            ImGui::Spacing();
            draw_centered_text(inner_w, "Drag & drop or select your legally obtained ADF, WHDLoad Disk.1, ZIP, LHA, or folder.", col_muted);
            draw_centered_text(inner_w, "Nothing copyrighted is bundled - everything lifts and compiles locally on your machine.", col_muted);
        }

        ImGui::Dummy(ImVec2(0.0f, 12.0f));

        // Primary Buttons Row (Centered)
        {
            const float btn1_w = 240.0f;
            const float btn2_w = 160.0f;
            const float total_w = btn1_w + btn2_w + 12.0f;
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (inner_w - total_w) * 0.5f));
            ImGui::BeginDisabled(busy);

            const bool primary_mint = ready_idle || st.selected_asset.empty();
            if (primary_mint) {
                ImGui::PushStyleColor(ImGuiCol_Button, col_mint);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col_mint_hov);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, col_mint);
                ImGui::PushStyleColor(ImGuiCol_Text, col_mint_txt);
            }
            const char* p_label = ready_idle ? "Play Wings of Fury"
                                : (!st.selected_asset.empty() ? "Choose Different Disk..." : "Choose Amiga Disk / Archive");
            if (ImGui::Button(p_label, ImVec2(btn1_w, 40.0f))) {
                if (ready_idle) trigger_build_or_play();
                else open_file_picker();
            }
            if (primary_mint) ImGui::PopStyleColor(4);

            ImGui::SameLine(0.0f, 12.0f);
            if (ImGui::Button(ready_idle ? "Rebuild from Folder..." : "Choose Folder...", ImVec2(btn2_w, 40.0f))) {
                open_folder_picker();
            }
            ImGui::EndDisabled();
        }

        ImGui::Spacing();
        if (ready_idle) {
            const std::string ok_s = "Built & Ready  -  " + built_exe.filename().string() + "  +  extracted/Wings_of_Fury/";
            draw_centered_text(inner_w, ok_s.c_str(), col_ok);
        } else {
            draw_centered_text(inner_w, st.asset_status.c_str(), st.asset_status_col);
        }

        ImGui::Spacing();

        // Action Row (Build & Play / Export / Cancel)
        {
            const float b_w = 235.0f;
            const float e_w = 205.0f;
            const float c_w = busy ? 90.0f : 0.0f;
            const float total_w = b_w + e_w + (busy ? (c_w + 20.0f) : 10.0f);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (inner_w - total_w) * 0.5f));

            const bool can_secondary = !busy && (ready_idle || !st.selected_asset.empty());
            ImGui::BeginDisabled(!can_secondary);
            const bool sec_mint = !st.selected_asset.empty();
            if (sec_mint) {
                ImGui::PushStyleColor(ImGuiCol_Button, col_mint);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col_mint_hov);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, col_mint);
                ImGui::PushStyleColor(ImGuiCol_Text, col_mint_txt);
            } else if (!ready_idle) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.114f, 0.306f, 0.847f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.145f, 0.388f, 0.922f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.114f, 0.306f, 0.847f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, col_main);
            }
            const char* s_label = ready_idle ? "Rebuild from Disk / Archive..."
                                : (ready ? "Rebuild & Play Wings of Fury" : "Build & Play Wings of Fury");
            if (ImGui::Button(s_label, ImVec2(b_w, 34.0f))) {
                if (ready_idle) open_file_picker();
                else trigger_build_or_play();
            }
            if (sec_mint || !ready_idle) ImGui::PopStyleColor(4);
            ImGui::EndDisabled();

            ImGui::SameLine(0.0f, 10.0f);
            ImGui::BeginDisabled(busy);
            if (ImGui::Button("Export Editable PNGs & WAVs", ImVec2(e_w, 34.0f))) {
                st.start_export_pngs();
            }
            ImGui::EndDisabled();

            if (busy) {
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.498f, 0.114f, 0.114f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.600f, 0.106f, 0.106f, 1.0f));
                if (ImGui::Button("Cancel", ImVec2(c_w, 34.0f))) {
                    st.cancel_flag.store(true);
                    st.append_log("[Cancel requested by user]");
                }
                ImGui::PopStyleColor(2);
            }
        }

        ImGui::Spacing();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 18.0f);
        ImGui::ProgressBar(prog, ImVec2(inner_w - 36.0f, 10.0f), "");
        draw_centered_text(inner_w, step_msg.c_str(), col_muted);

        ImGui::EndChild();
        ImGui::PopStyleVar();

        // Dependency Status Card
        const float dep_y = top_y + card_h + 10.0f;
        ImGui::SetCursorPos(ImVec2(pad_x, dep_y));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 10.0f));
        ImGui::BeginChild("##dep_card", ImVec2(content_w, dep_h), true);
        {
            ImGui::TextColored(col_dim, "BUILD DEPENDENCIES");
            ImGui::SameLine(std::max(220.0f, content_w - 395.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 3.0f));
            ImGui::BeginDisabled(busy);
            if (ImGui::Button("Recheck")) {
                const auto refreshed = check_dependencies();
                std::lock_guard<std::mutex> lk(st.ui_mtx);
                st.deps = refreshed;
            }
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, col_warn);
            if (ImGui::Button("Install Missing Dependencies")) {
                prepare_dep_install();
            }
            ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, col_mint);
            if (ImGui::Button("Download Links...")) {
                st.show_dep_modal = true;
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            ImGui::PopStyleVar();

            ImGui::Spacing();
            for (std::size_t i = 0; i < deps_copy.size(); ++i) {
                if (i > 0) ImGui::SameLine(0.0f, 10.0f);
                const auto& d = deps_copy[i];
                const ImVec4 c = d.ok ? col_ok : (d.required ? col_err : col_warn);
                const char* tag = d.ok ? "[OK] " : (d.required ? "[X] " : "[o] ");
                ImGui::TextColored(c, "%s%s", tag, d.name.c_str());
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", d.detail.c_str());
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();

        // Optional Collapsible Log Panel
        if (log_vis) {
            const float log_y = dep_y + dep_h + 8.0f;
            ImGui::SetCursorPos(ImVec2(pad_x, log_y));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.024f, 0.039f, 0.078f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
            ImGui::BeginChild("##log_box", ImVec2(content_w, log_h - 8.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
            for (const auto& line : log_copy) {
                ImGui::TextUnformatted(line.c_str());
            }
            if (scroll_log) ImGui::SetScrollHereY(1.0f);
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
        }

        // Footer Bar
        const float foot_y = static_cast<float>(h) - footer_h + 8.0f;
        ImGui::SetCursorPos(ImVec2(pad_x, foot_y + 4.0f));
        ImGui::TextColored(col_dim, "%s",
            ready_idle ? "Enter  Play   |   F5  Play   |   Esc  Exit   |   GNU GPL v3.0"
                       : "Enter  Choose / Build   |   F5  Build & Play   |   Esc  Exit   |   GNU GPL v3.0");

        ImGui::SetCursorPos(ImVec2(static_cast<float>(w) - pad_x - 245.0f, foot_y));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 4.0f));
        if (ImGui::Button("overrides/")) open_folder_in_os(st.repo_root / "overrides");
        ImGui::SameLine();
        if (ImGui::Button("shaders/"))   open_folder_in_os(st.repo_root / "shaders");
        ImGui::SameLine();
        if (ImGui::Button(log_vis ? "Hide Log" : "Log")) {
            std::lock_guard<std::mutex> lk(st.ui_mtx);
            st.log_visible = !st.log_visible;
        }
        ImGui::PopStyleVar();

        // Download Links Popup Window
        if (st.show_dep_modal) {
            ImGui::SetNextWindowSize(ImVec2(640.0f, 360.0f), ImGuiCond_Appearing);
            ImGui::SetNextWindowPos(ImVec2(static_cast<float>(w) * 0.5f, static_cast<float>(h) * 0.5f),
                                    ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 14.0f));
            if (ImGui::Begin("Required & Optional Dependencies - Download Links", &st.show_dep_modal,
                             ImGuiWindowFlags_NoCollapse)) {
                ImGui::TextColored(col_muted, "SDL3, Dear ImGui, and stb are fetched automatically by CMake during build.");
                ImGui::Separator();
                ImGui::Spacing();
                for (const auto& dl_item : kDepLinks) {
                    ImGui::TextColored(col_main, "%s", dl_item.name);
                    ImGui::SameLine(250.0f);
                    ImGui::TextColored(col_dim, "%s", dl_item.desc);
                    ImGui::PushID(dl_item.name);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 3.0f));
                    if (ImGui::Button(dl_item.url)) {
                        SDL_OpenURL(dl_item.url);
                    }
                    ImGui::PopStyleVar();
                    ImGui::PopID();
                    ImGui::Spacing();
                }
            }
            ImGui::End();
            ImGui::PopStyleVar();
        }

        // Install Confirmation Modal
        if (st.show_install_confirm) {
            ImGui::OpenPopup("Install Missing Dependencies?");
            st.show_install_confirm = false;
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 14.0f));
        if (ImGui::BeginPopupModal("Install Missing Dependencies?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextWrapped("%s", st.install_confirm_msg.c_str());
            ImGui::Spacing();
            if (ImGui::Button("Install Now", ImVec2(130.0f, 0.0f))) {
                st.start_install_deps(st.install_cmd);
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        if (st.show_info_popup) {
            ImGui::OpenPopup("Launcher Notice");
            st.show_info_popup = false;
        }
        if (ImGui::BeginPopupModal("Launcher Notice", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextColored(col_mint, "%s", st.info_popup_title.c_str());
            ImGui::Spacing();
            ImGui::TextWrapped("%s", st.info_popup_msg.c_str());
            ImGui::Spacing();
            if (ImGui::Button("OK", ImVec2(100.0f, 0.0f))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();

        ImGui::End();

        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(win);
    }

    st.cancel_flag.store(true);
    if (st.worker.joinable()) st.worker.join();

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DestroyContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
