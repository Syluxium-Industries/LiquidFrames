// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "common/config.hpp"
#include "common/layer_install.hpp"
#include "gpu/gpu.hpp"
#include "gpu/report.hpp"
#include "plugin_api.hpp"
#include "common/hook_ipc.hpp"
#include "desktop/active_window.hpp"

#include <fstream>
#include <algorithm>
#include <set>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

using namespace liquidframes;

namespace {

int usage() {
    std::puts(
        "liquidframes-cli " LIQUIDFRAMES_VERSION "\n"
        "\n"
        "Usage:\n"
        "  liquidframes-cli gpus                     List GPUs and what they support\n"
        "  liquidframes-cli report                   Make a short text report for bug reports\n"
        "  liquidframes-cli profiles                 Show the config file and its profiles\n"
        "  liquidframes-cli layer [install|uninstall] Show or change the per-user layer install\n"
        "  liquidframes-cli hook list                List running programs that can be hooked\n"
        "  liquidframes-cli hook on PID [PROFILE]    Turn frame generation on in a running program\n"
        "  liquidframes-cli hook off PID             Turn it off again\n"
        "  liquidframes-cli hook focused [SECONDS]   Wait, then hook the focused (X11/XWayland) window\n"
        "  liquidframes-cli status --json            Layer install and hookable programs, as JSON\n"
        "  liquidframes-cli game get PROCESS         A game's settings, as JSON\n"
        "  liquidframes-cli game set PROCESS K=V...  Change a game's settings (makes its profile if needed)\n"
        "  liquidframes-cli game reset PROCESS       Remove the game's own profile; it uses Default again\n"
        "  liquidframes-cli run [-p PROFILE] -- CMD  Run CMD with the layer enabled\n"
        "\n"
        "Steam launch options:  LIQUIDFRAMES=1 %command%   (or LIQUIDFRAMES=1 LIQUIDFRAMES_PROFILE=\"Name\" %command%)\n"
        "Set LIQUIDFRAMES_LOG=1 to print frame rates from the layer.");
    return 1;
}

int cmdGpus() {
    std::string err;
    auto gpus = enumerateGpus(&err);
    if (gpus.empty()) {
        std::fprintf(stderr, "no GPUs found: %s\n",
                     err.empty() ? "Vulkan lists no devices (is a Vulkan driver installed for your GPU?)" : err.c_str());
        return 1;
    }
    for (size_t i = 0; i < gpus.size(); ++i) {
        const auto& g = gpus[i];
        std::printf("[%zu] %s\n", i, g.name.c_str());
        std::printf("    vendor   %s (%04x:%04x), %s\n", std::string(vendorName(g.vendor)).c_str(), g.vendorId,
                    g.deviceId, std::string(typeName(g.type)).c_str());
        std::printf("    driver   %s %s, Vulkan %s\n", g.driverName.c_str(), g.driverVersion.c_str(),
                    g.apiVersion.c_str());
        std::printf("    memory   %.1f GiB device-local\n", double(g.localMemoryBytes) / (1024.0 * 1024 * 1024));
        if (!g.pciAddress.empty())
            std::printf("    pci      %s\n", g.pciAddress.c_str());
        std::printf("    uuid     %s\n", g.uuidString().c_str());
        std::printf("    fp16 %s | ext. memory %s | dma-buf %s | ext. semaphores %s | drm modifiers %s\n",
                    g.shaderFloat16 ? "yes" : "no", g.externalMemoryFd ? "yes" : "no", g.dmaBuf ? "yes" : "no",
                    g.externalSemaphoreFd ? "yes" : "no", g.drmModifiers ? "yes" : "no");
        std::printf("    host memory import %s (alignment %llu)\n", g.hostMemoryImport ? "yes" : "no",
                    static_cast<unsigned long long>(g.hostPointerAlignment));
        std::printf("    frame generation: %s, dual-GPU sharing: %s\n", g.canRunFrameGen() ? "supported" : "NOT supported",
                    g.canShareAcrossGpus() ? "supported" : "not supported");
    }
    return 0;
}

int cmdProfiles() {
    const auto file = defaultConfigPath();
    std::string err;
    const auto cfg = loadConfig(file, &err);
    std::printf("config %s%s\n", file.c_str(), std::filesystem::exists(file) ? "" : " (not created yet)");
    if (!err.empty())
        std::printf("error  %s\n", err.c_str());
    auto show = [](const Profile& p) {
        std::printf("  %-20s fg %-3s %2dx flow %.2f perf %-3s hdr %-3s %s | scaling %s %.0f%%",
                    p.name.c_str(), p.frameGen ? "on" : "off", p.multiplier, p.flowScale,
                    p.performanceMode ? "on" : "off", p.hdr ? "on" : "off",
                    std::string(toString(p.presentMode)).c_str(), std::string(toString(p.scaling)).c_str(),
                    p.renderScale * 100.0);
        if (p.adaptive) {
            p.fpsLimit > 0 ? std::printf(" | adaptive up to %d fps", p.fpsLimit) : std::printf(" | adaptive, matches the display");
            if (p.minBaseFps > 0) std::printf(", real frames only below %.0f fps", p.minBaseFps);
        }
        for (const auto& m : p.match)
            std::printf(" [%s]", m.c_str());
        std::puts("");
    };
    show(cfg.defaults);
    for (const auto& g : cfg.games)
        show(g);
    return 0;
}

int cmdHook(int argc, char** argv) {
    const std::string action = argc > 0 ? argv[0] : "list";
    auto printList = [] {
        auto layers = ipc::listLayers();
        if (layers.empty()) {
            std::puts("No hookable programs. Programs get the layer when they start while it is installed in "
                      "click-to-hook mode (liquidframes-cli layer install).");
            return;
        }
        std::printf("  %-7s %-28s %-11s %-6s %s\n", "PID", "PROGRAM", "SIZE", "STATE", "DETAILS");
        for (const auto& l : layers)
            std::printf("  %-7d %-28s %4ux%-6u %-6s %s%s%s\n", l.pid, l.process.c_str(), l.width, l.height,
                        l.active ? "hooked" : "idle", l.active ? ("profile " + l.profile).c_str() : "",
                        l.active && l.fps > 0 ? (", " + std::to_string(int(l.fps + 0.5)) + " -> " +
                                                 std::to_string(int(l.outputFps + 0.5)) + " fps").c_str() : "",
                        l.note.empty() ? "" : ("  ! " + l.note).c_str());
    };
    if (action == "list") { printList(); return 0; }
    if ((action == "on" || action == "off") && argc > 1) {
        const int pid = std::atoi(argv[1]);
        auto target = ipc::findHookable(pid);
        if (!target) { std::fprintf(stderr, "process %d has no LiquidFrames layer loaded\n", pid); return 1; }
        ipc::Command c;
        c.active = action == "on";
        c.profile = argc > 2 ? argv[2] : "auto";
        if (!ipc::sendCommand(target->pid, c)) { std::fputs("could not write the command\n", stderr); return 1; }
        std::printf("%s %s (pid %d)\n", c.active ? "hooking" : "unhooking", target->process.c_str(), target->pid);
        return 0;
    }
    if (action == "focused") {
        const int secs = argc > 1 ? std::atoi(argv[1]) : 10;
        for (int i = secs; i > 0; --i) {
            std::printf("\rclick the game window... %2d ", i);
            std::fflush(stdout);
            sleep(1);
        }
        std::puts("");
        std::string err;
        auto w = activeWindowX11(&err);
        if (!w) { std::fprintf(stderr, "no focused window: %s\n", err.c_str()); return 1; }
        std::printf("focused: \"%s\" (%s, pid %d)\n", w->title.c_str(), w->windowClass.c_str(), w->pid);
        auto target = ipc::findHookable(w->pid);
        if (!target) { std::fputs("that program has no LiquidFrames layer loaded\n", stderr); return 1; }
        ipc::Command c;
        c.active = true;
        ipc::sendCommand(target->pid, c);
        std::printf("hooking %s (pid %d)\n", target->process.c_str(), target->pid);
        return 0;
    }
    return usage();
}

int cmdLayer(const char* action) {
    std::string err;
    if (action && std::strcmp(action, "install") == 0) {
        if (!installLayer(loadConfig(defaultConfigPath()).hookMode == HookMode::Click, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    } else if (action && std::strcmp(action, "uninstall") == 0) {
        if (!uninstallLayer(&err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    } else if (action) {
        return usage();
    }
    const auto st = layerStatus();
    std::printf("library   %s\n", st.libraryPath.empty() ? "(not found next to this program)" : st.libraryPath.c_str());
    std::printf("manifest  %s\n", st.manifestPath.c_str());
    std::printf("installed %s%s\n", st.installed ? "yes" : "no",
                st.installed && !st.pointsToThisBuild ? (" (points to " + st.installedLibrary + ")").c_str() : "");
    if (st.systemInstalled)
        std::puts("system    a system-wide manifest is also installed");
    return 0;
}

int cmdRun(int argc, char** argv) {
    int i = 0;
    const char* profile = nullptr;
    for (; i < argc; ++i) {
        if (std::strcmp(argv[i], "--") == 0) { ++i; break; }
        if ((std::strcmp(argv[i], "-p") == 0 || std::strcmp(argv[i], "--profile") == 0) && i + 1 < argc)
            profile = argv[++i];
        else
            break;
    }
    if (i >= argc)
        return usage();
    setenv("LIQUIDFRAMES", "1", 1);
    unsetenv("DISABLE_LIQUIDFRAMES");
    if (profile)
        setenv("LIQUIDFRAMES_PROFILE", profile, 1);
    execvp(argv[i], argv + i);
    std::perror(argv[i]);
    return 127;
}

}

int main(int argc, char** argv) {
    if (argc < 2)
        return usage();
    const std::string cmd = argv[1];
    if (cmd == "gpus") return cmdGpus();
    if (cmd == "report") {
        const std::string text = buildReport();
        std::string err;
        const auto file = saveReport(text, &err);
        std::fputs(text.c_str(), stdout);
        if (file.empty()) std::fprintf(stderr, "\n%s\n", err.c_str());
        else std::fprintf(stderr, "\nSaved as %s\n", file.c_str());
        return file.empty() ? 1 : 0;
    }
    if (cmd == "profiles") return cmdProfiles();
    if (cmd == "hook") return cmdHook(argc - 2, argv + 2);
    if (cmd == "status") return cli::cmdStatus(argc - 2, argv + 2);
    if (cmd == "game") return cli::cmdGame(argc - 2, argv + 2);
    if (cmd == "layer") return cmdLayer(argc > 2 ? argv[2] : nullptr);
    if (cmd == "run") return cmdRun(argc - 2, argv + 2);
    return usage();
}
