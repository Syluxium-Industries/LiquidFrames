// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "common/processes.hpp"

#include "common/paths.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

namespace liquidframes {

std::vector<RunningProcess> listUserProcesses() {
    static const std::set<std::string> noise = {
        "bash", "zsh", "fish", "sh", "sudo", "systemd", "dbus-daemon", "dbus-broker", "pipewire",
        "wireplumber", "pipewire-pulse", "Xwayland", "kwin_wayland", "gnome-shell", "plasmashell",
        "xdg-desktop-portal", "gvfsd", "at-spi-bus-launcher", "at-spi2-registryd", "ssh-agent",
        "gpg-agent", "wineserver", "services.exe", "winedevice.exe", "plugplay.exe", "explorer.exe",
        "svchost.exe", "rpcss.exe", "tabtip.exe", "conhost.exe", "start.exe", "steam.exe",
        "steamwebhelper", "reaper", "pressure-vessel-wrap", "srt-bwrap", "pv-adverb"};

    std::vector<RunningProcess> out;
    std::set<std::string> seen;
    const uid_t me = getuid();
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/proc", ec)) {
        const auto pidStr = entry.path().filename().string();
        if (pidStr.empty() || !std::all_of(pidStr.begin(), pidStr.end(), ::isdigit))
            continue;
        struct stat st{};
        if (stat(entry.path().c_str(), &st) != 0 || st.st_uid != me)
            continue;

        std::ifstream in(entry.path() / "cmdline", std::ios::binary);
        std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (raw.empty())
            continue;

        RunningProcess p;
        p.pid = std::stoi(pidStr);
        size_t start = 0;
        while (start < raw.size()) {
            size_t end = raw.find('\0', start);
            if (end == std::string::npos) end = raw.size();
            std::string arg = raw.substr(start, end - start);
            if (toLower(arg).ends_with(".exe")) {
                auto pos = arg.find_last_of("/\\");
                p.name = pos == std::string::npos ? arg : arg.substr(pos + 1);
                p.wine = true;
                break;
            }
            start = end + 1;
        }
        if (p.name.empty()) {
            auto exe = fs::read_symlink(entry.path() / "exe", ec);
            if (ec) continue;
            p.name = exe.filename().string();
        }
        if (noise.count(p.name) || !seen.insert(toLower(p.name)).second)
            continue;
        out.push_back(p);
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        if (a.wine != b.wine) return a.wine;
        return toLower(a.name) < toLower(b.name);
    });
    return out;
}

}
