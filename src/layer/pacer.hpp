// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>

namespace liquidframes::layer {

struct PacerConfig {
    bool adaptive = false;
    uint32_t maxGenerated = 1;
    double minBaseFps = 0.0;
    int maxQueued = 3;
    double targetWaiting = 2.0;
    bool batched = false;
    double targetFps = 0;
    bool forceHdr = false;
    bool limitGame = false;
    bool fusion = false;
};

class Pacer {
public:
    explicit Pacer(const PacerConfig& c) : cfg_(c) {}

    void realFrame(double t);
    void displayed(double t);
    void refreshHint(double period) { hint_ = period; }

    struct Plan {
        uint32_t count = 0;
        std::array<float, 8> times{};
        double spacing = 0;
    };
    Plan plan(int waiting);

    double gameInterval() const;
    double refresh() const;
    double jitter() const;
    double spread() const;
    double evenShare() const;
    double recentInterval() const;
    double step() const { return lastStep_; }
    double correction() const { return correction_; }
    void limitGame();

private:
    PacerConfig cfg_;
    std::chrono::steady_clock::time_point limitNext_{};
    double lastReal_ = -1;
    double lastDt_ = 0;
    bool hitch_ = false;
    std::deque<double> intervals_;
    double lastShown_ = -1;
    std::deque<double> gaps_;
    double hint_ = 0;
    double phase_ = 0;
    double correction_ = 1.0;
    double waitingAvg_ = -1;
    double lastStep_ = 0;
};

}
