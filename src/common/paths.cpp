// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "common/paths.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

namespace liquidframes {

namespace {

fs::path envPath(const char* name) {
    const char* v = std::getenv(name);
    return (v && *v) ? fs::path(v) : fs::path();
}

std::vector<std::string> readCmdline(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::string> args;
    std::string cur;
    for (char c : raw) {
        if (c == '\0') {
            args.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty())
        args.push_back(cur);
    return args;
}

std::string baseNameAnySeparator(const std::string& p) {
    const auto pos = p.find_last_of("/\\");
    return pos == std::string::npos ? p : p.substr(pos + 1);
}

}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

fs::path homeDir() {
    auto h = envPath("HOME");
    return h.empty() ? fs::path("/tmp") : h;
}

fs::path xdgDataHome() {
    auto d = envPath("XDG_DATA_HOME");
    return d.empty() ? homeDir() / ".local/share" : d;
}

fs::path configDir() {
    auto d = envPath("XDG_CONFIG_HOME");
    return (d.empty() ? homeDir() / ".config" : d) / "liquidframes";
}

fs::path dataDir() { return xdgDataHome() / "liquidframes"; }

fs::path cacheDir() {
    auto d = envPath("XDG_CACHE_HOME");
    return (d.empty() ? homeDir() / ".cache" : d) / "liquidframes";
}

fs::path executableDir() {
    std::error_code ec;
    auto exe = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::current_path() : exe.parent_path();
}

std::string currentProcessName() {
    for (const auto& arg : readCmdline("/proc/self/cmdline")) {
        auto lower = toLower(arg);
        if (lower.size() > 4 && lower.ends_with(".exe"))
            return baseNameAnySeparator(arg);
    }
    std::error_code ec;
    auto exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec)
        return exe.filename().string();
    auto args = readCmdline("/proc/self/cmdline");
    return args.empty() ? std::string("unknown") : baseNameAnySeparator(args.front());
}

}
