// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "update/installer.hpp"

#include "common/paths.hpp"
#include "update/http.hpp"
#include "update/sha256.hpp"

extern "C" {
#include "monocypher-ed25519.h"
}

#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <system_error>
#include <vector>

extern char** environ;

namespace liquidframes::update {

namespace fs = std::filesystem;

namespace {

constexpr const char* kDownloads = "https://liquidframes.syluxium.com/downloads/";
constexpr size_t kMaxFile = 256u << 20;

#ifndef LIQUIDFRAMES_UPDATE_KEY
#define LIQUIDFRAMES_UPDATE_KEY ""
#endif

bool hexBytes(const std::string& h, uint8_t* out, size_t n) {
    if (h.size() != n * 2) return false;
    for (size_t i = 0; i < n; ++i) {
        auto v = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int a = v(h[2 * i]), b = v(h[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        out[i] = uint8_t(a * 16 + b);
    }
    return true;
}

bool base64(const std::string& in, std::vector<uint8_t>& out) {
    uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else if (c == '=') break;
        else if (std::isspace(static_cast<unsigned char>(c))) continue;
        else return false;
        acc = (acc << 6) | uint32_t(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(uint8_t(acc >> bits));
        }
    }
    return true;
}

bool publicKey(uint8_t key[32]) { return hexBytes(LIQUIDFRAMES_UPDATE_KEY, key, 32); }

std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string fileSha256(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    Sha256 h;
    std::vector<char> buf(1 << 16);
    while (f) {
        f.read(buf.data(), std::streamsize(buf.size()));
        if (f.gcount() > 0) h.add(buf.data(), size_t(f.gcount()));
    }
    return Sha256::hex(h.finish());
}

int runWait(std::vector<std::string> args) {
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    const int r = posix_spawnp(&pid, argv[0], &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (r != 0) return -1;
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

}

const char* Installation::fileKey() const {
    switch (kind) {
        case InstallKind::AppImage: return "appimage";
        case InstallKind::Run: return "run";
        case InstallKind::UserInstall:
        case InstallKind::Folder: return "tarball";
        default: return "";
    }
}

const char* Installation::describe() const {
    switch (kind) {
        case InstallKind::AppImage: return "AppImage";
        case InstallKind::Run: return ".run file";
        case InstallKind::UserInstall: return "installed for this user";
        case InstallKind::SystemInstall: return "installed for everyone";
        case InstallKind::Folder: return "unpacked folder";
        case InstallKind::SystemPackage: return "system package";
        default: return "development build";
    }
}

bool Installation::selfUpdatable() const {
    return kind == InstallKind::AppImage || kind == InstallKind::Run || kind == InstallKind::UserInstall ||
           kind == InstallKind::Folder;
}

Installation detectInstallation() {
    Installation i;
    if (const char* a = std::getenv("APPIMAGE"); a && *a) {
        i.kind = InstallKind::AppImage;
        i.target = a;
        return i;
    }
    if (const char* r = std::getenv("LIQUIDFRAMES_RUN"); r && *r) {
        i.kind = InstallKind::Run;
        i.target = r;
        return i;
    }
    std::error_code ec;
    const fs::path root = fs::weakly_canonical(executableDir() / "..", ec);
    if (ec) return i;
    if (fs::exists(root / "system-package", ec)) {
        i.kind = InstallKind::SystemPackage;
        i.target = root;
    } else if (root == fs::weakly_canonical(dataDir() / "app", ec)) {
        i.kind = InstallKind::UserInstall;
        i.target = root;
    } else if (root == "/opt/liquidframes") {
        i.kind = InstallKind::SystemInstall;
        i.target = root;
    } else if (fs::exists(root / "install.sh") && fs::exists(root / "bin" / "liquidframes")) {
        i.kind = InstallKind::Folder;
        i.target = root;
    }
    return i;
}

bool updateKeyConfigured() {
    uint8_t k[32];
    return publicKey(k);
}

bool verifySignature(const std::string& version, int rev, const std::string& key, const std::string& sha256hex,
                     const std::string& sigBase64) {
    uint8_t pub[32];
    if (!publicKey(pub)) return false;
    std::vector<uint8_t> sig;
    if (!base64(sigBase64, sig) || sig.size() != 64) return false;
    const std::string msg = "liquidframes-update v1 " + version + " " + std::to_string(rev) + " " + key + " " + lower(sha256hex);
    return crypto_ed25519_check(sig.data(), pub, reinterpret_cast<const uint8_t*>(msg.data()), msg.size()) == 0;
}

Installer::~Installer() {
    if (worker_.joinable()) worker_.join();
}

bool Installer::canInstall(const Latest& l, std::string* why) const {
    auto no = [&](const char* w) {
        if (why) *why = w;
        return false;
    };
    const Installation in = detectInstallation();
    if (!in.selfUpdatable()) return no("this copy cannot update itself; use the download page");
    if (!updateKeyConfigured()) return no("this build has no update key; use the download page");
    auto it = l.files.find(in.fileKey());
    if (it == l.files.end()) return no("no matching file for this copy; use the download page");
    if (it->second.url.rfind(kDownloads, 0) != 0) return no("the file is not on the LiquidFrames download server");
    if (it->second.sig.empty()) return no("the file is not signed; use the download page");
    return true;
}

void Installer::start(const Latest& l) {
    {
        std::lock_guard g(lock_);
        if (state_ == InstallState::Downloading || state_ == InstallState::Verifying || state_ == InstallState::Installing)
            return;
        state_ = InstallState::Downloading;
        error_.clear();
    }
    progress_ = 0;
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, l] { run(l); });
}

void Installer::fail(const std::string& e) {
    std::lock_guard g(lock_);
    state_ = InstallState::Failed;
    error_ = e;
}

void Installer::run(Latest l) {
    std::string why;
    if (!canInstall(l, &why)) return fail(why);
    const Installation in = detectInstallation();
    const FileEntry f = l.files.at(in.fileKey());
    std::error_code ec;
    const bool single = in.kind == InstallKind::AppImage || in.kind == InstallKind::Run;
    const fs::path stage = single ? in.target.parent_path() / ("." + in.target.filename().string() + ".update")
                                  : cacheDir() / "update" / (std::string("download-") + in.fileKey());
    fs::create_directories(stage.parent_path(), ec);
    std::string err;
    if (!httpDownload(f.url, stage, kMaxFile, [this](uint64_t done, uint64_t total) {
            if (total > 0) progress_ = double(done) / double(total);
        }, err)) {
        fs::remove(stage, ec);
        return fail("download failed: " + err);
    }
    {
        std::lock_guard g(lock_);
        state_ = InstallState::Verifying;
    }
    const std::string got = fileSha256(stage);
    if (got.empty() || got != lower(f.sha256)) {
        fs::remove(stage, ec);
        return fail("the downloaded file does not match its checksum");
    }
    if (!verifySignature(l.version, l.rev, in.fileKey(), got, f.sig)) {
        fs::remove(stage, ec);
        return fail("the downloaded file is not signed by Syluxium Industries");
    }
    {
        std::lock_guard g(lock_);
        state_ = InstallState::Installing;
    }
    fs::path relaunch;
    if (single) {
        if (chmod(stage.c_str(), 0755) != 0 || std::rename(stage.c_str(), in.target.c_str()) != 0) {
            fs::remove(stage, ec);
            return fail("cannot replace " + in.target.string());
        }
        relaunch = in.target;
    } else {
        const fs::path dir = cacheDir() / "update" / "unpacked";
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        if (runWait({"tar", "-xzf", stage.string(), "-C", dir.string()}) != 0) {
            fs::remove(stage, ec);
            return fail("the downloaded archive could not be unpacked");
        }
        fs::remove(stage, ec);
        fs::path top;
        for (const auto& e : fs::directory_iterator(dir, ec))
            if (e.is_directory() && fs::exists(e.path() / "install.sh") && fs::exists(e.path() / "bin" / "liquidframes")) top = e.path();
        if (top.empty()) return fail("the downloaded archive is not a LiquidFrames release");
        if (in.kind == InstallKind::UserInstall) {
            if (runWait({"sh", (top / "install.sh").string()}) != 0) return fail("the installer reported a problem");
            relaunch = dataDir() / "app" / "bin" / "liquidframes";
        } else {
            const fs::path old = in.target.string() + ".before-update";
            fs::remove_all(old, ec);
            fs::rename(in.target, old, ec);
            if (ec) return fail("cannot replace " + in.target.string() + ": " + ec.message());
            fs::rename(top, in.target, ec);
            if (ec) {
                std::error_code back;
                fs::rename(old, in.target, back);
                return fail("cannot move the new version into place: " + ec.message());
            }
            fs::remove_all(old, ec);
            relaunch = in.target / "bin" / "liquidframes";
        }
        fs::remove_all(dir, ec);
    }
    std::lock_guard g(lock_);
    state_ = InstallState::Done;
    version_ = l.version;
    relaunch_ = relaunch;
}

InstallState Installer::state() const {
    std::lock_guard g(lock_);
    return state_;
}

double Installer::progress() const { return progress_; }

std::string Installer::error() const {
    std::lock_guard g(lock_);
    return error_;
}

std::string Installer::installedVersion() const {
    std::lock_guard g(lock_);
    return version_;
}

bool Installer::relaunch() const {
    fs::path target;
    {
        std::lock_guard g(lock_);
        if (state_ != InstallState::Done) return false;
        target = relaunch_;
    }
    std::string exe = target.string();
    std::string sh = "/bin/sh", flag = "-c", script = "sleep 1; exec \"$0\"";
    char* argv[] = {sh.data(), flag.data(), script.data(), exe.data(), nullptr};
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSID);
    std::vector<char*> env;
    for (char** e = environ; *e; ++e) {
        const std::string v(*e);
        if (v.rfind("APPIMAGE=", 0) == 0 || v.rfind("APPDIR=", 0) == 0 || v.rfind("ARGV0=", 0) == 0 ||
            v.rfind("OWD=", 0) == 0 || v.rfind("LIQUIDFRAMES_RUN=", 0) == 0)
            continue;
        env.push_back(*e);
    }
    env.push_back(nullptr);
    pid_t pid = 0;
    const int r = posix_spawn(&pid, sh.c_str(), nullptr, &at, argv, env.data());
    posix_spawnattr_destroy(&at);
    return r == 0;
}

}
