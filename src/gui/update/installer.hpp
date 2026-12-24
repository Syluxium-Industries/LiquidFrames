// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "update/update_check.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

namespace liquidframes::update {

enum class InstallKind { Unknown, AppImage, Run, UserInstall, SystemInstall, Folder, SystemPackage };

struct Installation {
    InstallKind kind = InstallKind::Unknown;
    std::filesystem::path target;
    const char* fileKey() const;
    const char* describe() const;
    bool selfUpdatable() const;
};

Installation detectInstallation();
bool updateKeyConfigured();
bool verifySignature(const std::string& version, int rev, const std::string& key, const std::string& sha256hex,
                     const std::string& sigBase64);

enum class InstallState { Idle, Downloading, Verifying, Installing, Done, Failed };

class Installer {
public:
    ~Installer();
    bool canInstall(const Latest& l, std::string* why = nullptr) const;
    void start(const Latest& l);
    InstallState state() const;
    double progress() const;
    std::string error() const;
    std::string installedVersion() const;
    bool relaunch() const;

private:
    void run(Latest l);
    void fail(const std::string& e);
    mutable std::mutex lock_;
    InstallState state_ = InstallState::Idle;
    std::string error_, version_;
    std::filesystem::path relaunch_;
    std::atomic<double> progress_{0};
    std::thread worker_;
};

}
