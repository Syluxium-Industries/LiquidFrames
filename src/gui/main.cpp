// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "common/layer_install.hpp"
#include "common/paths.hpp"
#include "common/png.hpp"
#include "common/config.hpp"
#include "dbus.hpp"
#include "gpu/gpu.hpp"
#include "overlay/overlay.hpp"
#include "platform/renderer.hpp"
#include "platform/window.hpp"
#include "ui/app.hpp"
#include "ui/style.hpp"
#include "ui/theme.hpp"

#include "imgui.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>

namespace {

using namespace liquidframes;

int probeCommand() {
    dbus::Connection bus;
    if (bus.open()) bus.requestName("io.github.liquidframes");
    ui::WindowProbe probe(&bus);
    probe.start();
    std::optional<WindowInfo> found;
    std::string err;
    while (!probe.poll(found, err)) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if (found) std::printf("focused window: \"%s\" class=%s pid=%d via %s\n", found->title.c_str(),
                           found->windowClass.c_str(), found->pid, found->source.c_str());
    else std::printf("no focused window: %s\n", err.c_str());
    return found ? 0 : 1;
}

int fullscreenCommand(int pid, bool on) {
    dbus::Connection bus;
    bus.open();
    ui::WindowProbe probe(&bus);
    probe.setFullscreen(pid, on);
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    probe.tick();
    return 0;
}

int overlayCommand(bool edit) {
    overlay::Overlay shown;
    if (!shown.available()) {
        std::fprintf(stderr, "liquidframes: %s\n", shown.problem().c_str());
        return 1;
    }
    const auto gpus = enumerateGpus();
    const auto file = defaultConfigPath();
    shown.setEditing(edit);
    std::filesystem::file_time_type stamp{};
    bool first = true;
    for (;;) {
        std::error_code ec;
        const auto changed = std::filesystem::last_write_time(file, ec);
        if (first || (!ec && changed != stamp)) {
            first = false;
            stamp = changed;
            shown.configure(loadConfig(file).overlay, gpus);
        }
        if (shown.tick()) {
            Config config = loadConfig(file);
            config.overlay = shown.config();
            saveConfig(config, file);
            stamp = std::filesystem::last_write_time(file, ec);
            if (edit && !shown.editing()) return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

int screenshots(const char* dir) {
    int w = 1180, h = 800;
    if (const char* size = std::getenv("LIQUIDFRAMES_SCREENSHOT_SIZE")) std::sscanf(size, "%dx%d", &w, &h);
    ImGui::CreateContext();
    ui::setup(1.0f);
    {
    gui::Renderer renderer(nullptr, w, h);
    ui::App app(nullptr);
    std::filesystem::create_directories(dir);
    auto shot = [&](const std::string& name) {
        for (int i = 0; i < 4; ++i) {
            ImGui::GetIO().DisplaySize = ImVec2(float(w), float(h));
            ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
            renderer.newFrame();
            ImGui::NewFrame();
            app.frame();
            ImGui::Render();
            renderer.render(ImGui::GetDrawData());
        }
        writePng(std::filesystem::path(dir) / name, uint32_t(w), uint32_t(h), renderer.readback());
    };
    for (int i = 0; i < 5; ++i) {
        app.showPage(i);
        shot("page-" + std::to_string(i) + ".png");
    }
    app.showPage(1);
    app.selectGame(1);
    shot("page-1-game.png");
    app.showAbout();
    shot("page-4-about.png");
    }
    ImGui::DestroyContext();
    return 0;
}

}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "cli") == 0) {
        const std::string cli = (executableDir() / "liquidframes-cli").string();
        argv[1] = const_cast<char*>(cli.c_str());
        execv(cli.c_str(), argv + 1);
        std::perror(cli.c_str());
        return 127;
    }
    setenv("DISABLE_LIQUIDFRAMES", "1", 1);
    if (argc > 1 && std::strcmp(argv[1], "--probe") == 0) return probeCommand();
    if (argc > 1 && std::strcmp(argv[1], "--overlay") == 0)
        return overlayCommand(argc > 2 && std::strcmp(argv[2], "edit") == 0);
    if (argc > 3 && std::strcmp(argv[1], "--fullscreen") == 0)
        return fullscreenCommand(std::atoi(argv[2]), std::strcmp(argv[3], "on") == 0);
    refreshInstalledLayerCopy();

    try {
        if (const char* shots = std::getenv("LIQUIDFRAMES_SCREENSHOT"); shots && *shots) return screenshots(shots);

        {
            const Config start = loadConfig(defaultConfigPath());
            ui::updateTheme(start.theme, start.accent);
        }
        gui::Window window("LiquidFrames", 1180, 800, ui::backgroundPixel());
        ImGui::CreateContext();
        ui::setup(window.scale());
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
        pio.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) {
            static_cast<gui::Window*>(ImGui::GetIO().UserData)->setClipboard(text);
        };
        pio.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* {
            return static_cast<gui::Window*>(ImGui::GetIO().UserData)->clipboard();
        };
        io.UserData = &window;
        {
            gui::Renderer renderer(&window, 0, 0);
            ui::App app(&window);
            window.show();
            auto last = std::chrono::steady_clock::now();
            auto lastDraw = last;
            int extraFrames = 2;
            while (window.pump() && !app.quitRequested()) {
                if (app.tickOverlay()) window.markDirty();
                const auto now = std::chrono::steady_clock::now();
                const bool timer = now - lastDraw >= std::chrono::milliseconds(app.idleRedrawMs());
                if (!window.dirty() && !timer && extraFrames == 0) {
                    window.wait(app.overlayEditing() ? 8 : std::min(app.idleRedrawMs(), 100));
                    continue;
                }
                extraFrames = window.dirty() ? 2 : std::max(0, extraFrames - 1);
                window.clearDirty();
                io.DisplaySize = ImVec2(float(window.width()), float(window.height()));
                io.DeltaTime = std::max(1e-4f, std::chrono::duration<float>(now - last).count());
                last = now;
                renderer.newFrame();
                ImGui::NewFrame();
                app.frame();
                ImGui::Render();
                window.updateCursor();
                renderer.render(ImGui::GetDrawData());
                lastDraw = now;
            }
            app.saveNow();
        }
        ImGui::DestroyContext();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "liquidframes: %s\n", e.what());
        return 1;
    }
}
