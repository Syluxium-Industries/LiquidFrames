// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "common/game_files.hpp"

#include "common/paths.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cctype>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace liquidframes::gamefiles {

namespace {

constexpr const char* kXess = "libxess.dll";
constexpr const char* kBackup = "libxess.dll.liquidframes-original";
constexpr const char* kFolder = "liquidframes-fsr";
constexpr const char* kMarker = "installed-by-liquidframes.txt";

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

std::vector<char> readAll(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool sameFile(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (!fs::is_regular_file(a, ec) || !fs::is_regular_file(b, ec)) return false;
    if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec) return false;
    return readAll(a) == readAll(b);
}

fs::path findIn(const fs::path& dir, const char* name) {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.is_regular_file(ec) && lower(e.path().filename().string()) == name) return e.path();
    return {};
}

std::string fingerprint(const fs::path& p) {
    const auto data = readAll(p);
    uint64_t h = 1469598103934665603ull;
    for (char c : data) h = (h ^ uint8_t(c)) * 1099511628211ull;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%016llx-%zu", static_cast<unsigned long long>(h), data.size());
    return buf;
}

std::string recordedFingerprint(const fs::path& folder) {
    std::ifstream m(folder / kFolder / kMarker);
    std::string line;
    while (std::getline(m, line))
        if (line.rfind("fingerprint ", 0) == 0) return line.substr(12);
    return {};
}

bool ours(const fs::path& folder, const Bundle& b) {
    const fs::path f = findIn(folder, kXess);
    if (f.empty()) return false;
    if (sameFile(f, b.xess)) return true;
    const std::string recorded = recordedFingerprint(folder);
    return !recorded.empty() && recorded == fingerprint(f);
}

bool copyAtomic(const fs::path& from, const fs::path& to, std::string* error) {
    std::error_code ec;
    const fs::path tmp = to.string() + ".liquidframes-new";
    fs::copy_file(from, tmp, fs::copy_options::overwrite_existing, ec);
    if (!ec) fs::rename(tmp, to, ec);
    if (ec) {
        fs::remove(tmp, ec);
        if (error) *error = "could not write " + to.string() + ": " + ec.message();
        return false;
    }
    return true;
}

}

Bundle bundle() {
    Bundle b;
    const fs::path dir = executableDir();
    for (const auto& d : {dir / "windows", dir / "../lib/liquidframes/windows", dir / "../lib64/liquidframes/windows",
                          dir / "../share/liquidframes/windows"}) {
        std::error_code ec;
        if (fs::is_regular_file(d / kXess, ec) && fs::is_regular_file(d / "amd_fidelityfx_dx12.dll", ec)) {
            b.xess = fs::weakly_canonical(d / kXess, ec);
            b.fsr = fs::weakly_canonical(d / "amd_fidelityfx_dx12.dll", ec);
            if (fs::is_regular_file(d / "LICENSE-AMD-FidelityFX.txt", ec)) b.fsrLicense = d / "LICENSE-AMD-FidelityFX.txt";
            return b;
        }
    }
    return b;
}

fs::path findXessFolder(const fs::path& gameExe, const fs::path& loadedXess) {
    std::error_code ec;
    if (!loadedXess.empty() && fs::is_regular_file(loadedXess, ec)) return loadedXess.parent_path();
    if (gameExe.empty()) return {};
    const fs::path exeDir = gameExe.parent_path();
    if (!findIn(exeDir, kXess).empty()) return exeDir;
    fs::path root = exeDir;
    for (int i = 0; i < 3 && root.has_parent_path() && root.parent_path() != root; ++i) {
        const std::string parent = lower(root.parent_path().filename().string());
        if (parent == "common" || parent == "games" || parent == "steamapps") break;
        root = root.parent_path();
    }
    int visited = 0;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end && visited < 50000; it.increment(ec), ++visited) {
        if (it.depth() > 7) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(ec) && lower(it->path().filename().string()) == kXess) return it->path().parent_path();
    }
    return {};
}

State state(const fs::path& folder, const Bundle& b) {
    std::error_code ec;
    if (folder.empty() || !fs::is_directory(folder, ec)) return State::NoXess;
    const fs::path f = findIn(folder, kXess);
    if (f.empty()) return fs::exists(folder / kBackup, ec) ? State::NotInstalled : State::NoXess;
    if (sameFile(f, b.xess)) {
        return sameFile(folder / kFolder / "amd_fidelityfx_dx12.dll", b.fsr) ? State::Installed : State::Outdated;
    }
    return ours(folder, b) ? State::Outdated : State::NotInstalled;
}

bool install(const fs::path& folder, const Bundle& b, std::string* error) {
    if (!b.ok()) {
        if (error) *error = "this copy of LiquidFrames has no FSR 3.1 files";
        return false;
    }
    std::error_code ec;
    const fs::path current = findIn(folder, kXess);
    if (current.empty() && !fs::exists(folder / kBackup, ec)) {
        if (error) *error = "no libxess.dll in " + folder.string();
        return false;
    }
    if (!current.empty() && !ours(folder, b)) {
        fs::rename(current, folder / kBackup, ec);
        if (ec) {
            if (error) *error = "could not back up " + current.string() + ": " + ec.message();
            return false;
        }
    }
    const fs::path sub = folder / kFolder;
    fs::create_directories(sub, ec);
    if (ec) {
        if (error) *error = "could not create " + sub.string() + ": " + ec.message();
        return false;
    }
    if (!copyAtomic(b.fsr, sub / "amd_fidelityfx_dx12.dll", error)) return false;
    if (!b.fsrLicense.empty() && !copyAtomic(b.fsrLicense, sub / "LICENSE-AMD-FidelityFX.txt", error)) return false;
    {
        std::ofstream m(sub / kMarker);
        m << "LiquidFrames put these files here so the game's XeSS option runs AMD FSR 3.1.\n"
             "libxess.dll next to this folder is LiquidFrames' stand-in; the game's own file was renamed to "
          << kBackup << ".\nTo undo it, choose another scaler for this game in LiquidFrames (Games page).\n"
          << "fingerprint " << fingerprint(b.xess) << "\n";
    }
    return copyAtomic(b.xess, folder / kXess, error);
}

bool remove(const fs::path& folder, const Bundle& b, std::string* error) {
    std::error_code ec;
    const fs::path current = findIn(folder, kXess);
    const bool backup = fs::exists(folder / kBackup, ec);
    if (!current.empty() && ours(folder, b)) {
        if (backup) fs::rename(folder / kBackup, folder / kXess, ec);
        else fs::remove(current, ec);
    } else if (current.empty() && backup) {
        fs::rename(folder / kBackup, folder / kXess, ec);
    } else if (backup) {
        fs::remove(folder / kBackup, ec);
    }
    if (ec) {
        if (error) *error = "could not restore the game's libxess.dll in " + folder.string() + ": " + ec.message();
        return false;
    }
    if (fs::exists(folder / kFolder / kMarker, ec)) fs::remove_all(folder / kFolder, ec);
    return true;
}

}
