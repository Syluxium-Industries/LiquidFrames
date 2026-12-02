// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace liquidframes::update {

struct Release {
    std::string version, date, title, summary, updated, url;
    std::vector<std::string> added, improved, fixed, notes;
};

struct FileEntry {
    std::string name, url, sha256, sig;
};

struct Latest {
    std::string version, download, url, title, summary, channel;
    int rev = 0;
    std::map<std::string, FileEntry> files;
    std::vector<Release> newer;
};

enum class State { Off, Idle, Checking, UpToDate, Available, Failed };

int compareVersions(const std::string& a, const std::string& b);
std::optional<Latest> evaluate(const std::string& json, const std::string& installed, int installedRev, bool arm,
                               std::string* error = nullptr);

class Checker {
public:
    Checker(std::string installed, int installedRev, bool arm);
    ~Checker();
    void start(bool force);
    State state() const;
    Latest latest() const;
    std::string error() const;
    int64_t lastCheck() const;

private:
    void run(bool force);
    std::string installed_;
    int installedRev_;
    bool arm_;
    mutable std::mutex lock_;
    State state_ = State::Idle;
    Latest latest_;
    std::string error_;
    int64_t lastCheck_ = 0;
    std::thread worker_;
    std::atomic<bool> busy_{false};
};

}
