// the Linux host: SDL3 window and events, the recompiled game on Vulkan
#include <SDL3/SDL.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include <imgui.h>
#include <backends/imgui_impl_sdl3.h>

#include "app/app.h"
#include "common/cmr.h"
#include "core/input.h"
#include "core/log.h"
#include "gpu/backend.h"
#include "image_symbols.h"
#include "kernel/kernel.h"

namespace {

std::string Narrow(const wchar_t* w) {
    std::string s;
    for (; w && *w; w++) s.push_back(*w < 0x80 ? char(*w) : '?');
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++)
        if (!std::strcmp(argv[i], "--instance") && i + 1 < argc) {
            setenv("INSTANCE", std::to_string(std::atoi(argv[i + 1])).c_str(), 1);
        }
    std::string log = app::kGame.log;
    if (app::Instance() > 1) log += "-" + std::to_string(app::Instance());
    logx::Init((app::ExeDir() / "logs").string(), log);

    app::Load();
    if (app::kGame.init) app::kGame.init();
    app::LogSystem();

    app::GameFiles game;
    if (!app::FindGame(game)) return 1;
    if (!app::PrepareGameCode(game)) return 1;

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        LOGE("host: %s", SDL_GetError());
        return 1;
    }
    app::Mode out = app::Output();
    SDL_Window* window = SDL_CreateWindow(Narrow(app::kGame.title).c_str(), int(out.width), int(out.height),
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!window) {
        LOGE("host: %s", SDL_GetError());
        return 1;
    }
    app::SetWindow(window);
    app::ApplyDisplay();
    SDL_ShowWindow(window);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    if (!ImGui_ImplSDL3_InitForVulkan(window)) {
        LOGE("host: the overlay could not be set up");
        return 1;
    }

    input::Init();
    if (app::kGame.window) app::kGame.window(window);
    std::string hdd = app::Instance() > 1 ? "hdd" + std::to_string(app::Instance()) : "hdd";
    if (app::Instance())
        SDL_SetWindowTitle(window, (Narrow(app::kGame.title) + " [" + std::to_string(app::Instance()) + "]").c_str());

    if (!kernel::Boot(std::move(game.xbe), IMAGE_XBE, game.dir.string(), (app::ExeDir() / hdd).string())) {
        LOGE("host: the game failed to start");
        return 1;
    }

    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            // the renderer builds ImGui frames on its own thread: the same lock the window procedure takes on Windows
            {
                std::lock_guard lock(app::UiLock());
                ImGui_ImplSDL3_ProcessEvent(&event);
                cmr::menu::Event(&event);
            }
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
            // F3 saves the frame's draws and targets when XBE_CAPTURE_DIR names a folder
            if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F3) gpu::g_capture = true;
        }
        SDL_Delay(10);
    }
    logx::Flush();
    kernel::Shutdown(0);
    return 0;
}
