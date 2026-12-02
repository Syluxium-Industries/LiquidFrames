// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "layer/game_data.hpp"

#include <sys/uio.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>
#include <vector>

namespace liquidframes::layer {

namespace {

constexpr uint64_t kMagic = 0x3141544144474c46ull;

bool readSelf(uint64_t address, void* out, size_t bytes) {
    iovec local{out, bytes};
    iovec remote{reinterpret_cast<void*>(address), bytes};
    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == ssize_t(bytes);
}

}

bool GameData::snapshot(GameDataBlock& out) {
    if (!address_) {
        if (polls_++ % 120 != 0) return false;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator("/tmp", ec)) {
            if (e.path().filename().string().rfind("liquidframes-gamedata-0x", 0) != 0) continue;
            std::ifstream f(e.path());
            std::string text;
            if (!f || !(f >> text)) continue;
            const uint64_t a = std::strtoull(text.c_str(), nullptr, 16);
            GameDataBlock probe{};
            if (!a || !readSelf(a, &probe, sizeof probe) || probe.magic != kMagic || probe.version != 1) continue;
            address_ = a;
            break;
        }
        if (!address_) return false;
    }
    for (int i = 0; i < 4; ++i) {
        GameDataBlock b{};
        if (!readSelf(address_, &b, sizeof b) || b.magic != kMagic) {
            address_ = 0;
            return false;
        }
        if (b.seq & 1u) continue;
        uint32_t again = 0;
        if (!readSelf(address_ + offsetof(GameDataBlock, seq), &again, sizeof again) || again != b.seq) continue;
        out = b;
        return true;
    }
    return false;
}


}
