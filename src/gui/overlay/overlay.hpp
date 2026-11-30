// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "common/config.hpp"
#include "gpu/gpu.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace liquidframes::overlay {

uint32_t parseColor(const std::string& text, uint32_t fallback);
std::string formatColor(uint32_t rgb);
bool validHotkey(const std::string& text);

struct Card {
    std::string pci;
    std::string name;
    bool nvidia = false;
    bool display = false;
};
std::vector<Card> knownCards(const std::vector<GpuInfo>& gpus);

class Overlay {
public:
    Overlay();
    ~Overlay();
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    void configure(const OverlayConfig& config, const std::vector<GpuInfo>& gpus);
    bool tick();

    const OverlayConfig& config() const;
    bool available() const;
    bool showing() const;
    const std::string& problem() const;
    const std::string& hotkeyProblem() const;

    void setPreview(bool on);
    bool preview() const;
    void setEditing(bool on);
    bool editing() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}
