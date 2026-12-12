// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "layer/pacer.hpp"

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

namespace liquidframes::layer {

namespace {
constexpr size_t kIntervals = 12;
constexpr double kOutlier = 4.0;
constexpr size_t kGaps = 120;
constexpr double kHitch = 0.1;
constexpr double kEven = 0.002;

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(v.size() / 2), v.end());
    return v[v.size() / 2];
}
}

void Pacer::realFrame(double t) {
    if (lastReal_ >= 0) {
        const double dt = t - lastReal_;
        const double m = gameInterval();
        hitch_ = m > 0 && dt > kHitch && dt > m * 3.0;
        if (m > 0 && (dt > m * kOutlier || dt < m / kOutlier)) intervals_.clear();
        lastDt_ = dt;
        if (dt > 0) intervals_.push_back(dt);
        if (intervals_.size() > kIntervals) intervals_.pop_front();
    }
    lastReal_ = t;
}

void Pacer::displayed(double t) {
    if (lastShown_ >= 0 && t > lastShown_) {
        gaps_.push_back(t - lastShown_);
        if (gaps_.size() > kGaps) gaps_.pop_front();
    }
    lastShown_ = t;
}

double Pacer::gameInterval() const {
    return median(std::vector<double>(intervals_.begin(), intervals_.end()));
}

double Pacer::refresh() const {
    if (gaps_.size() >= 8) {
        std::vector<double> g(gaps_.begin(), gaps_.end());
        std::sort(g.begin(), g.end());
        const double measured = g[g.size() / 4];
        if (measured > 0.002 && measured < 0.1) return measured;
    }
    return hint_ > 0 ? hint_ : 1.0 / 60.0;
}

double Pacer::jitter() const {
    if (gaps_.size() < 8) return 0;
    double sum = 0, sq = 0;
    for (double g : gaps_) { sum += g; sq += g * g; }
    const double n = double(gaps_.size()), mean = sum / n;
    return std::sqrt(std::max(0.0, sq / n - mean * mean));
}

double Pacer::recentInterval() const {
    const double m = gameInterval();
    if (m <= 0 || lastDt_ <= 0) return m;
    return std::clamp(lastDt_, m * 0.5, m * 2.0);
}

double Pacer::spread() const {
    if (gaps_.size() < 8) return 0;
    std::vector<double> g(gaps_.begin(), gaps_.end());
    std::sort(g.begin(), g.end());
    return g[g.size() * 9 / 10] - g[g.size() / 10];
}

double Pacer::evenShare() const {
    if (gaps_.size() < 8) return 0;
    const double m = median(std::vector<double>(gaps_.begin(), gaps_.end()));
    size_t even = 0;
    for (double g : gaps_) even += std::abs(g - m) <= kEven;
    return double(even) / double(gaps_.size());
}

void Pacer::limitGame() {
    if (!cfg_.limitGame || cfg_.adaptive) return;
    const double period = refresh();
    if (period <= 0) return;
    using clock = std::chrono::steady_clock;
    const auto interval = std::chrono::duration_cast<clock::duration>(
        std::chrono::duration<double>(period * double(cfg_.maxGenerated + 1)));
    const auto now = clock::now();
    if (limitNext_.time_since_epoch().count() == 0 || now - limitNext_ > interval) {
        limitNext_ = now + interval;
        return;
    }
    if (limitNext_ - now > std::chrono::milliseconds(1)) std::this_thread::sleep_until(limitNext_ - std::chrono::milliseconds(1));
    while (clock::now() < limitNext_) std::this_thread::yield();
    limitNext_ += interval;
}

Pacer::Plan Pacer::plan(int waiting) {
    Plan p;
    const double typical = gameInterval();
    if (hitch_) {
        phase_ = 0;
        return p;
    }
    const double interval = cfg_.adaptive ? typical : recentInterval();
    const double perInterval = refresh() > 0 && interval > 0 ? interval / refresh() : 1.0;
    const int maxQueued = cfg_.batched ? std::max(cfg_.maxQueued, int(std::ceil(perInterval)) + 1) : cfg_.maxQueued;
    const uint32_t room = waiting < 0 ? cfg_.maxGenerated : uint32_t(std::max(0, maxQueued - waiting - 1));
    if (!cfg_.adaptive) {
        p.count = std::min(cfg_.maxGenerated, room);
        for (uint32_t i = 0; i < p.count && i < p.times.size(); ++i) p.times[i] = float(i + 1) / float(p.count + 1);
        p.spacing = interval > 0 ? interval / double(p.count + 1) : 0;
        return p;
    }

    if (interval <= 0) {
        p.count = std::min(1u, cfg_.maxGenerated);
        p.times[0] = 0.5f;
        return p;
    }
    if (cfg_.minBaseFps > 0 && 1.0 / typical < cfg_.minBaseFps) {
        phase_ = 0;
        lastStep_ = 1;
        return p;
    }

    if (waiting >= 0 && cfg_.targetFps <= 0) {
        waitingAvg_ = waitingAvg_ < 0 ? double(waiting) : waitingAvg_ * 0.8 + double(waiting) * 0.2;
        const double perFrame = refresh() > 0 ? interval / refresh() : 1.0;
        const double target = cfg_.targetWaiting + (cfg_.batched ? std::max(0.0, perFrame - 2.0) : 0.0);
        const double off = waitingAvg_ - target;
        if (std::abs(off) > 1.0) correction_ += 0.01 * (off - std::copysign(1.0, off));
        else correction_ = 1.0 + (correction_ - 1.0) * 0.95;
        correction_ = std::clamp(correction_, 0.9, 1.4);
    }
    const double period = cfg_.targetFps > 0 ? 1.0 / cfg_.targetFps : refresh();
    const double step = period / interval * (cfg_.targetFps > 0 ? 1.0 : correction_);
    lastStep_ = step;
    if (step >= 1.0) {
        phase_ = 0;
        return p;
    }

    const double tolerance = 0.25 * step;
    double pos = phase_;
    while (p.count < cfg_.maxGenerated && p.count < p.times.size()) {
        const double next = pos + step;
        if (next >= 1.0 - tolerance) break;
        p.times[p.count++] = float(next);
        pos = next;
    }
    phase_ = std::clamp(pos + step - 1.0, 0.0, 0.999);
    if (waiting >= maxQueued && p.count > room) p.count = room;
    return p;
}

}
