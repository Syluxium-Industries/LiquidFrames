// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "common/hook_ipc.hpp"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

namespace liquidframes::ipc {

namespace fs = std::filesystem;

namespace {

std::map<std::string, std::string> readKv(const fs::path& p) {
    std::map<std::string, std::string> kv;
    std::ifstream in(p);
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq != std::string::npos) kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return kv;
}

bool writeAtomic(const fs::path& p, const std::string& content) {
    const auto tmp = p.string() + ".tmp" + std::to_string(getpid());
    {
        std::ofstream out(tmp, std::ios::trunc);
        out << content;
        if (!out) return false;
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);
    return !ec;
}

std::string oneLine(std::string s) {
    for (char& c : s)
        if (c == '\n' || c == '\r') c = ' ';
    return s;
}

bool alive(int pid) { return pid > 0 && (kill(pid, 0) == 0 || errno == EPERM); }

fs::path statusPath(int pid) { return runtimeDir() / (std::to_string(pid) + ".status"); }
fs::path commandPath(int pid) { return runtimeDir() / (std::to_string(pid) + ".cmd"); }

}

fs::path runtimeDir() {
    static const fs::path* dir = new fs::path([] {
        if (const char* o = std::getenv("LIQUIDFRAMES_RUNTIME_DIR"); o && *o) return fs::path(o);
        const uid_t uid = getuid();
        fs::path tmp = fs::path("/tmp") / ("liquidframes-" + std::to_string(uid));
        ::mkdir(tmp.c_str(), 0700);
        struct stat st{};
        if (::lstat(tmp.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == uid && (st.st_mode & 077) == 0)
            return tmp;
        const char* home = std::getenv("HOME");
        fs::path fallback = fs::path(home && *home ? home : "/tmp") / ".cache/liquidframes/run";
        std::error_code ec;
        fs::create_directories(fallback, ec);
        fs::permissions(fallback, fs::perms::owner_all, ec);
        return fallback;
    }());
    return *dir;
}

bool writeStatus(const LayerStatus& s) {
    std::ostringstream o;
    o << "pid=" << s.pid << "\nprocess=" << oneLine(s.process) << "\nactive=" << (s.active ? 1 : 0)
      << "\nprofile=" << oneLine(s.profile) << "\nwidth=" << s.width << "\nheight=" << s.height << "\nfps=" << s.fps
      << "\noutput_fps=" << s.outputFps << "\nlatency_ms=" << s.latencyMs << "\njitter_ms=" << s.jitterMs << "\nspread_ms=" << s.spreadMs << "\neven_share=" << s.evenShare << "\nnote=" << oneLine(s.note) << "\ngame_gpu=" << oneLine(s.gameGpu) << "\nfg_gpu=" << oneLine(s.frameGenGpu) << "\nupscaling=" << oneLine(s.upscaling) << "\ngame_exe=" << oneLine(s.gameExe) << "\nxess_file=" << oneLine(s.xessFile) << "\nupdated=" << std::time(nullptr) << "\n";
    return writeAtomic(statusPath(s.pid), o.str());
}

std::optional<LayerStatus> readStatus(int pid) {
    auto kv = readKv(statusPath(pid));
    if (kv.empty()) return std::nullopt;
    LayerStatus s;
    s.pid = pid;
    s.process = kv["process"];
    s.active = kv["active"] == "1";
    s.profile = kv["profile"];
    s.width = uint32_t(std::strtoul(kv["width"].c_str(), nullptr, 10));
    s.height = uint32_t(std::strtoul(kv["height"].c_str(), nullptr, 10));
    s.fps = std::strtod(kv["fps"].c_str(), nullptr);
    s.outputFps = std::strtod(kv["output_fps"].c_str(), nullptr);
    s.latencyMs = std::strtod(kv["latency_ms"].c_str(), nullptr);
    s.jitterMs = std::strtod(kv["jitter_ms"].c_str(), nullptr);
    s.spreadMs = std::strtod(kv["spread_ms"].c_str(), nullptr);
    s.evenShare = std::strtod(kv["even_share"].c_str(), nullptr);
    s.note = kv["note"];
    s.gameGpu = kv["game_gpu"];
    s.frameGenGpu = kv["fg_gpu"];
    s.upscaling = kv["upscaling"];
    s.gameExe = kv["game_exe"];
    s.xessFile = kv["xess_file"];
    s.updated = std::strtoll(kv["updated"].c_str(), nullptr, 10);
    return s;
}

std::vector<LayerStatus> listLayers() {
    std::vector<LayerStatus> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(runtimeDir(), ec)) {
        const auto name = e.path().filename().string();
        if (!name.ends_with(".status")) continue;
        const int pid = std::atoi(name.c_str());
        if (!alive(pid)) {
            removeStatus(pid);
            continue;
        }
        if (auto s = readStatus(pid)) out.push_back(*s);
    }
    return out;
}

void removeStatus(int pid) {
    std::error_code ec;
    fs::remove(statusPath(pid), ec);
    fs::remove(commandPath(pid), ec);
}

bool sendCommand(int pid, Command c) {
    if (c.sequence == 0) {
        auto prev = readCommand(pid);
        c.sequence = (prev ? prev->sequence : 0) + 1;
    }
    std::ostringstream o;
    o << "active=" << (c.active ? 1 : 0) << "\nprofile=" << oneLine(c.profile) << "\nsequence=" << c.sequence << "\n";
    return writeAtomic(commandPath(pid), o.str());
}

std::optional<Command> readCommand(int pid) {
    auto kv = readKv(commandPath(pid));
    if (kv.empty()) return std::nullopt;
    Command c;
    c.active = kv["active"] == "1";
    c.profile = kv.count("profile") && !kv["profile"].empty() ? kv["profile"] : "auto";
    c.sequence = std::strtoull(kv["sequence"].c_str(), nullptr, 10);
    return c;
}

int parentPid(int pid) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto close = s.rfind(')');
    if (close == std::string::npos) return 0;
    std::istringstream rest(s.substr(close + 1));
    std::string state;
    int ppid = 0;
    rest >> state >> ppid;
    return ppid;
}

bool isAncestor(int ancestor, int pid) {
    for (int i = 0; i < 64 && pid > 1; ++i) {
        if (pid == ancestor) return true;
        pid = parentPid(pid);
    }
    return false;
}

std::optional<LayerStatus> findHookable(int windowPid) {
    if (windowPid <= 0) return std::nullopt;
    auto layers = listLayers();
    for (const auto& l : layers)
        if (l.pid == windowPid) return l;
    for (const auto& l : layers)
        if (isAncestor(windowPid, l.pid)) return l;
    for (const auto& l : layers)
        if (isAncestor(l.pid, windowPid)) return l;
    return std::nullopt;
}

}
