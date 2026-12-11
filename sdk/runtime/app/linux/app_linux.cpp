// the host side on Linux: SDL3 window, settings, game files
#include <SDL3/SDL.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/crypto.h"
#include "kernel/disc.h"

extern const char kImageSha1[];  // the xbe this build was made from, written by build-linux.sh

namespace app {

namespace {

const char* kModes[] = {"fullscreen", "borderless", "windowed"};

SDL_Window* g_window = nullptr;

std::filesystem::path SettingsFile() { return ExeDir() / kGame.settings; }

std::string Narrow(const wchar_t* w) {
    // the game's titles are ASCII; anything else falls back to '?'
    std::string s;
    for (; w && *w; w++) s.push_back(*w < 0x80 ? char(*w) : '?');
    return s;
}

}  // namespace

Settings& Get() {
    static Settings s;
    return s;
}

void Load() {
    Settings& s = Get();
    toml::table t;
    try {
        t = toml::parse_file(SettingsFile().string());
    } catch (...) {
        return;
    }
    std::string mode = t["display_mode"].value_or(std::string(kModes[uint32_t(s.display_mode)]));
    for (uint32_t i = 0; i < 3; i++)
        if (mode == kModes[i]) s.display_mode = DisplayMode(i);
    s.width = t["width"].value_or(s.width);
    s.height = t["height"].value_or(s.height);
    s.render_percent = t["render_percent"].value_or(s.render_percent);
    s.fps_cap = t["fps_cap"].value_or(s.fps_cap);
    s.vsync = t["vsync"].value_or(s.vsync);
    s.aniso = t["anisotropic_filtering"].value_or(s.aniso);
    s.custom_textures = t["custom_textures"].value_or(s.custom_textures);
    s.dump_textures = t["dump_textures"].value_or(s.dump_textures);
    s.dump_2d_only = t["dump_2d_only"].value_or(s.dump_2d_only);
    s.texture_dump_format = std::min(t["texture_dump_format"].value_or(s.texture_dump_format), 1u);
    s.sharp_2d = t["sharp_2d"].value_or(s.sharp_2d);
    s.aa = std::min(t["anti_aliasing"].value_or(s.aa), 2u);
    s.brightness = std::clamp(t["brightness"].value_or(s.brightness), 50u, 150u);
    s.gamma = std::clamp(t["gamma"].value_or(s.gamma), 50u, 150u);
    s.join_ip = t["join_ip"].value_or(s.join_ip);
    for (const Option& o : kGame.options) {
        if (o.flag) *o.flag = t[o.key].value_or(*o.flag);
        else *o.value = t[o.key].value_or(*o.value);
    }
    if (kGame.load) kGame.load(&t);
}

namespace {

toml::table Table() {
    const Settings& s = Get();
    toml::table t{{"display_mode", kModes[uint32_t(s.display_mode)]},
                  {"width", int64_t(s.width)},
                  {"height", int64_t(s.height)},
                  {"render_percent", int64_t(s.render_percent)},
                  {"fps_cap", int64_t(s.fps_cap)},
                  {"vsync", s.vsync},
                  {"anisotropic_filtering", int64_t(s.aniso)},
                  {"custom_textures", s.custom_textures},
                  {"dump_textures", s.dump_textures},
                  {"dump_2d_only", s.dump_2d_only},
                  {"texture_dump_format", int64_t(s.texture_dump_format)},
                  {"sharp_2d", s.sharp_2d},
                  {"anti_aliasing", int64_t(s.aa)},
                  {"brightness", int64_t(s.brightness)},
                  {"gamma", int64_t(s.gamma)},
                  {"join_ip", s.join_ip}};
    for (const Option& o : kGame.options) {
        if (o.flag) t.insert(o.key, *o.flag);
        else t.insert(o.key, int64_t(*o.value));
    }
    if (kGame.save) kGame.save(&t);
    return t;
}

}  // namespace

void Save() {
    std::ofstream f(SettingsFile());
    f << Table() << "\n";
}

void LogSettings() {
    std::ostringstream text;
    text << Table();
    std::istringstream lines(text.str());
    LOGR("Settings:");
    for (std::string line; std::getline(lines, line);)
        if (!line.empty()) LOGR("  %s", line.c_str());
}

std::filesystem::path ExeDir() {
    static const std::filesystem::path dir = [] {
        char buf[4096];
        ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (n <= 0) return std::filesystem::current_path();
        buf[n] = 0;
        return std::filesystem::path(buf).parent_path();
    }();
    return dir;
}

int Instance() {
    static const int n = [] {
        const char* e = std::getenv("INSTANCE");
        return e ? std::max(0, std::min(8, std::atoi(e))) : 0;
    }();
    return n;
}

void* Window() { return g_window; }

void SetWindow(void* w) { g_window = static_cast<SDL_Window*>(w); }

std::recursive_mutex& UiLock() {
    static std::recursive_mutex m;
    return m;
}

Mode Desktop() {
    SDL_DisplayID display = SDL_GetPrimaryDisplay();
    const SDL_DisplayMode* m = display ? SDL_GetDesktopDisplayMode(display) : nullptr;
    if (m && m->w > 0 && m->h > 0) return {uint32_t(m->w), uint32_t(m->h)};
    return {1280, 720};
}

Mode Output() {
    const Settings& s = Get();
    if (s.width && s.height) return {s.width, s.height};
    return Desktop();
}

bool Widescreen() {
    static std::atomic<uint64_t> key{~0ull};
    static std::atomic<bool> wide{true};
    const Settings& s = Get();
    uint64_t k = uint64_t(s.width) << 32 | s.height;
    if (key.exchange(k) != k) {
        Mode m = Output();
        wide = m.width * 2 >= m.height * 3;
    }
    return wide;
}

namespace {

Mode CachedOutput() {
    static std::mutex lock;
    static Mode mode{};
    const Settings& s = Get();
    std::lock_guard<std::mutex> guard(lock);
    if (!mode.height || mode.width != Output().width || mode.height != Output().height) mode = Output();
    return mode;
}

}  // namespace

float RenderScale(uint32_t guest_height) {
    float h = CachedOutput().height * (Get().render_percent / 100.0f);
    return guest_height ? std::max(h / guest_height, 0.1f) : 1.0f;
}

void ApplyDisplay() {
    SDL_Window* w = g_window;
    if (!w) return;
    const Settings& s = Get();
    if (s.display_mode == DisplayMode::Windowed) {
        SDL_SetWindowFullscreen(w, false);
        Mode out = Output();
        SDL_SetWindowSize(w, int(out.width), int(out.height));
        SDL_SetWindowPosition(w, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    } else {
        // borderless and fullscreen both use the desktop mode; the game's resolution scales the frame inside it
        SDL_SetWindowFullscreenMode(w, nullptr);
        SDL_SetWindowFullscreen(w, true);
    }
}

bool OpenSplash() { return false; }
void SplashFirstFrame() {}
void CloseSplash() {}
void OpenGameWindow(bool apply) {
    if (g_window) SDL_ShowWindow(g_window);
    if (apply) ApplyDisplay();
}
bool StartHandover() { return false; }
bool HandingOver() { return false; }
void FinishHandover() {}

void LogSystem() {
    utsname u{};
    uname(&u);
    LOGR("system: %s %s %s", u.sysname, u.release, u.machine);
    LogSettings();
}

namespace {

// the game folder: CMR_ASSETS, else assets beside the exe or in any folder above it (the build output), else the
// working directory's
std::filesystem::path FindAssets() {
    std::error_code ec;
    if (const char* env = std::getenv("CMR_ASSETS")) {
        std::filesystem::path dir = env;
        if (std::filesystem::is_directory(dir, ec)) return std::filesystem::absolute(dir, ec);
    }
    std::filesystem::path dir = ExeDir();
    for (int i = 0; i < 6; i++) {
        if (std::filesystem::is_directory(dir / "assets", ec)) return dir / "assets";
        if (!dir.has_parent_path() || dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    std::filesystem::path cwd = std::filesystem::current_path(ec);
    if (!ec && std::filesystem::is_directory(cwd / "assets", ec)) return cwd / "assets";
    return {};
}

bool ReadHostFile(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return !out.empty();
}

}  // namespace

std::string Sha1(const std::vector<uint8_t>& data) {
    alignas(8) uint8_t ctx[128];
    uint8_t digest[20];
    crypto::ShaInit(ctx);
    crypto::ShaUpdate(ctx, data.data(), data.size());
    crypto::ShaFinal(ctx, digest);
    std::string hex;
    for (uint8_t b : digest) {
        hex += "0123456789abcdef"[b >> 4];
        hex += "0123456789abcdef"[b & 15];
    }
    return hex;
}

bool FindGame(GameFiles& game) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path assets = FindAssets();
    std::vector<fs::path> isos;
    if (!assets.empty())
        for (auto& e : fs::directory_iterator(assets, ec)) {
            std::string ext = e.path().extension().string();
            for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".iso" && e.is_regular_file(ec)) isos.push_back(e.path());
        }
    std::sort(isos.begin(), isos.end());

    // the first copy with this build's xbe wins, the extracted files before any image; another release is kept to
    // offer, as the game would run its own data under this code
    GameFiles other;
    std::unique_ptr<kernel::Disc> other_disc;
    fs::path other_name;
    auto consider = [&](const fs::path& name, std::vector<uint8_t> xbe, std::unique_ptr<kernel::Disc> disc) {
        std::string sha = Sha1(xbe);
        bool match = sha == kImageSha1;
        LOGR("Game: %s in %s, sha1 %s%s", IMAGE_XBE, name.string().c_str(), sha.c_str(),
             match ? "" : ", another release");
        if (match) {
            game = {assets, std::move(xbe)};
            kernel::MountDisc(std::move(disc));
            return true;
        }
        if (other_name.empty()) {
            other = {assets, std::move(xbe)};
            other_disc = std::move(disc);
            other_name = name;
        }
        return false;
    };

    std::vector<uint8_t> xbe;
    if (!assets.empty() && ReadHostFile(assets / IMAGE_XBE, xbe) && consider(assets, std::move(xbe), nullptr))
        return true;
    for (const fs::path& iso : isos) {
        auto disc = std::make_unique<kernel::Disc>();
        std::string error;
        if (!disc->Open(iso, error)) {
            LOGW("game: %s: %s", iso.string().c_str(), error.c_str());
            continue;
        }
        if (!disc->Load(IMAGE_XBE, xbe)) {
            LOGW("game: %s has no %s", iso.string().c_str(), IMAGE_XBE);
            continue;
        }
        if (consider(iso, std::move(xbe), std::move(disc))) return true;
    }

    if (other_name.empty()) {
        LOGE("%s", Narrow(kGame.missing).c_str());
        std::fprintf(stderr, "%s\n", Narrow(kGame.missing).c_str());
        return false;
    }
    // no message box here: the terminal asks
    std::fprintf(stderr,
                 "%s is a different release of the game than this build was made from, and will most likely crash.\n"
                 "Start it anyway? [y/N] ",
                 other_name.filename().string().c_str());
    std::fflush(stderr);
    int answer = std::getchar();
    if (answer != 'y' && answer != 'Y') return false;
    game = std::move(other);
    kernel::MountDisc(std::move(other_disc));
    return true;
}

void Pace() {
    using clock = std::chrono::steady_clock;
    static clock::time_point next = clock::now();
    uint32_t cap = Get().fps_cap;
    if (cap == kFpsCapRefresh) cap = 0;  // the compositor paces a v-synced window
    // a v-synced swap already waits for the display's blank: sleeping to the same rate as well lands the next frame
    // just past a blank now and then, and that frame shows twice. Only a cap below the refresh rate is worth keeping.
    if (cap && Get().vsync) {
        SDL_DisplayID display = g_window ? SDL_GetDisplayForWindow(g_window) : SDL_GetPrimaryDisplay();
        const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(display);
        if (mode && mode->refresh_rate > 0 && float(cap) + 1 >= mode->refresh_rate) cap = 0;
    }
    auto now = clock::now();
    if (!cap) {
        next = now;
        return;
    }
    auto period = std::chrono::nanoseconds(1000000000ull / cap);
    next += period;
    if (next < now - period) next = now;
    while (clock::now() + std::chrono::milliseconds(2) < next) SDL_Delay(1);
    while (clock::now() < next) std::this_thread::yield();
}

}  // namespace app
