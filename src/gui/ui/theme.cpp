// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ui/theme.hpp"

#include "dbus.hpp"
#include "ui/style.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <tuple>

namespace liquidframes::ui {

namespace {

using Clock = std::chrono::steady_clock;

struct Seed {
    ImU32 bg, card, text, a, b;
    bool operator==(const Seed&) const = default;
};

float ch(ImU32 c, int shift) { return float((c >> shift) & 255) / 255.0f; }

ImU32 make(float r, float g, float b, unsigned alpha = 255) {
    auto q = [](float v) { return unsigned(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return IM_COL32(q(r), q(g), q(b), alpha);
}

ImU32 mix(ImU32 x, ImU32 y, float t) {
    return make(ch(x, 0) + (ch(y, 0) - ch(x, 0)) * t, ch(x, 8) + (ch(y, 8) - ch(x, 8)) * t,
                ch(x, 16) + (ch(y, 16) - ch(x, 16)) * t);
}

ImU32 alpha(ImU32 c, unsigned a) { return (c & 0x00ffffffu) | (a << 24); }

float lum(ImU32 c) {
    auto lin = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * lin(ch(c, 0)) + 0.7152f * lin(ch(c, 8)) + 0.0722f * lin(ch(c, 16));
}

float contrast(ImU32 x, ImU32 y) {
    const float a = lum(x), b = lum(y);
    return (std::max(a, b) + 0.05f) / (std::min(a, b) + 0.05f);
}

ImU32 readable(ImU32 c, ImU32 on, float need) {
    const bool darken = lum(on) > 0.4f;
    for (int i = 0; i < 20 && contrast(c, on) < need; ++i) c = mix(c, darken ? col::rgb(0) : col::rgb(0xffffff), 0.08f);
    return c;
}

constexpr ImU32 kWhite = col::rgb(0xffffff), kBlack = col::rgb(0);

void classic() {
    using col::rgb;
    col::bg = rgb(0x0a1222); col::header = rgb(0x0d1a33); col::headerEnd = rgb(0x0a1630); col::card = rgb(0x111c33);
    col::tile = rgb(0x0f1b31); col::listBg = rgb(0x0d1830); col::border = rgb(0x1d2d4f); col::raised = rgb(0x182644);
    col::text = rgb(0xe6f0ff); col::bodyText = rgb(0xb4c6e4); col::muted = rgb(0x8ea3c7); col::textDim = rgb(0x5a6f94);
    col::faint = rgb(0x5f769e); col::tabText = rgb(0xa9bbdb); col::cardTitle = rgb(0x7dd3fc); col::accent = rgb(0x22d3ee);
    col::accent2 = rgb(0x34d399); col::accentHi = rgb(0x67e8f9); col::accent2Hi = rgb(0x6ee7b7); col::orbHi = rgb(0xa5f3fc);
    col::orbLo = rgb(0x10b981); col::onAccent = rgb(0x04151c); col::link = rgb(0x22d3ee); col::input = rgb(0x0b1529);
    col::inputBorder = rgb(0x22355a); col::control = rgb(0x2f4a7a); col::popup = rgb(0x13213d); col::tableHeader = rgb(0x13213d); col::frameHover = rgb(0x102040);
    col::frameActive = rgb(0x12264a); col::button = rgb(0x172742); col::buttonHover = rgb(0x1d3156);
    col::buttonActive = rgb(0x24406e); col::buttonBorder = rgb(0x263b63); col::buttonText = rgb(0xdbe8ff);
    col::buttonOff = rgb(0x121e36); col::disabledFill = rgb(0x1c2c4a); col::scrollActive = rgb(0x3a5a90);
    col::hoverWash = rgb(0xffffff, 13); col::rowAlt = rgb(0xffffff, 6); col::knob = rgb(0xe6f0ff); col::knobHot = rgb(0xffffff); col::knobRing = rgb(0, 0);
    col::heroA = rgb(0x10294a); col::heroB = rgb(0x0b2a35); col::heroBorder = rgb(0x1f3a5f); col::statusBg = rgb(0x08101f);
    col::statusLine = rgb(0x16243f); col::selection = rgb(0x0e7490, 200); col::modalDim = rgb(0x050a14, 170);
    col::notice = rgb(0x0e7490); col::noticeHover = rgb(0x0891b2); col::noticeActive = rgb(0x155e75);
    col::noticeText = rgb(0xe6f0ff); col::good = rgb(0x6ee7b7); col::warn = rgb(0xfcd34d); col::warnStrong = rgb(0xfbbf24);
    col::bad = rgb(0xfca5a5); col::info = rgb(0x67e8f9); col::goodFill = rgb(0x34d399, 38);
    col::warnFill = rgb(0xfbbf24, 36); col::badFill = rgb(0xf87171, 38); col::infoFill = rgb(0x22d3ee, 36);
}

void derive(const Seed& s) {
    const bool dark = lum(s.bg) < 0.25f;
    const ImU32 lift = dark ? kWhite : kBlack;
    col::bg = s.bg;
    col::card = s.card;
    col::text = s.text;
    col::header = mix(s.bg, s.card, 0.55f);
    col::headerEnd = mix(s.bg, s.card, 0.25f);
    col::tile = mix(s.bg, s.card, 0.75f);
    col::listBg = mix(s.bg, s.card, 0.4f);
    col::border = mix(s.card, s.text, dark ? 0.13f : 0.14f);
    col::raised = mix(s.card, s.text, 0.06f);
    col::bodyText = mix(s.text, s.card, 0.2f);
    col::muted = mix(s.text, s.card, dark ? 0.36f : 0.32f);
    col::textDim = mix(s.text, s.card, 0.58f);
    col::faint = mix(s.text, s.card, 0.52f);
    col::tabText = mix(s.text, s.card, 0.25f);
    col::accent = s.a;
    col::accent2 = s.b;
    col::accentHi = mix(s.a, kWhite, 0.3f);
    col::accent2Hi = mix(s.b, kWhite, 0.3f);
    col::orbHi = mix(s.a, kWhite, 0.55f);
    col::orbLo = mix(s.b, kBlack, 0.2f);
    const ImU32 mid = mix(s.a, s.b, 0.5f);
    col::onAccent = lum(mid) > 0.36f ? mix(mid, kBlack, 0.88f) : kWhite;
    col::link = readable(s.a, s.card, 3.6f);
    col::cardTitle = readable(dark ? mix(s.a, kWhite, 0.35f) : mix(s.a, kBlack, 0.3f), s.card, 4.5f);
    col::input = dark ? mix(s.bg, s.card, 0.2f) : mix(s.card, kWhite, 0.5f);
    col::inputBorder = mix(s.card, s.text, dark ? 0.17f : 0.2f);
    col::control = mix(s.card, s.text, dark ? 0.27f : 0.34f);
    col::popup = mix(s.card, lift, dark ? 0.03f : 0.0f);
    col::tableHeader = mix(s.card, s.text, 0.05f);
    col::frameHover = mix(col::input, s.a, 0.07f);
    col::frameActive = mix(col::input, s.a, 0.12f);
    col::button = mix(s.card, s.text, dark ? 0.07f : 0.06f);
    col::buttonHover = mix(s.card, s.text, dark ? 0.12f : 0.1f);
    col::buttonActive = mix(s.card, s.a, 0.3f);
    col::buttonBorder = mix(s.card, s.text, dark ? 0.18f : 0.2f);
    col::buttonText = mix(s.text, s.card, 0.06f);
    col::buttonOff = mix(s.card, s.text, 0.03f);
    col::disabledFill = mix(s.card, s.text, 0.08f);
    col::scrollActive = mix(s.card, s.text, 0.38f);
    col::hoverWash = alpha(s.text, dark ? 13 : 16);
    col::rowAlt = alpha(s.text, dark ? 6 : 8);
    col::knob = dark ? mix(kWhite, s.text, 0.5f) : kWhite;
    col::knobHot = kWhite;
    col::knobRing = dark ? col::rgb(0, 0) : col::control;
    col::heroA = mix(s.card, s.a, dark ? 0.12f : 0.1f);
    col::heroB = mix(s.card, s.b, dark ? 0.1f : 0.08f);
    col::heroBorder = mix(s.card, s.a, dark ? 0.22f : 0.3f);
    col::statusBg = dark ? mix(s.bg, kBlack, 0.25f) : mix(s.bg, s.text, 0.04f);
    col::statusLine = col::border;
    col::selection = alpha(readable(s.a, s.bg, 1.6f), dark ? 150 : 90);
    col::modalDim = dark ? alpha(mix(s.bg, kBlack, 0.5f), 170) : alpha(mix(s.text, kBlack, 0.3f), 90);
    col::notice = mix(s.a, kBlack, dark ? 0.4f : 0.2f);
    col::noticeHover = mix(s.a, kBlack, dark ? 0.28f : 0.1f);
    col::noticeActive = mix(s.a, kBlack, dark ? 0.5f : 0.32f);
    col::noticeText = contrast(col::notice, kWhite) >= 3.0f ? kWhite : mix(s.a, kBlack, 0.88f);
    if (dark) {
        col::good = col::rgb(0x6ee7b7); col::warn = col::rgb(0xfcd34d); col::warnStrong = col::rgb(0xfbbf24);
        col::bad = col::rgb(0xfca5a5);
    } else {
        col::good = col::rgb(0x047857); col::warn = col::rgb(0xa16207); col::warnStrong = col::rgb(0xb45309);
        col::bad = col::rgb(0xb91c1c);
    }
    col::info = readable(dark ? mix(s.a, kWhite, 0.3f) : mix(s.a, kBlack, 0.3f), s.card, 4.5f);
    col::good = readable(col::good, s.card, 4.5f);
    col::warn = readable(col::warn, s.card, 4.5f);
    col::warnStrong = readable(col::warnStrong, s.card, 4.5f);
    col::bad = readable(col::bad, s.card, 4.5f);
    col::goodFill = alpha(col::good, dark ? 40 : 34);
    col::warnFill = alpha(col::warn, dark ? 36 : 30);
    col::badFill = alpha(col::bad, dark ? 40 : 30);
    col::infoFill = alpha(col::info, dark ? 36 : 30);
}

const AccentOption* findAccent(const std::string& id) {
    for (const auto& a : accentOptions())
        if (id == a.id) return &a;
    return nullptr;
}

std::optional<ImU32> parseRgb(const std::string& v) {
    int r = -1, g = -1, b = -1;
    char c1 = 0, c2 = 0;
    std::istringstream in(v);
    if (!(in >> r >> c1 >> g >> c2 >> b) || c1 != ',' || c2 != ',') return std::nullopt;
    if (r < 0 || g < 0 || b < 0 || r > 255 || g > 255 || b > 255) return std::nullopt;
    return IM_COL32(r, g, b, 255);
}

struct System {
    bool known = false;
    bool kde = false;
    bool dark = true;
    std::optional<Seed> full;
    std::optional<ImU32> accent;
    std::string source;
};

std::filesystem::path kdeglobals() {
    const char* x = std::getenv("XDG_CONFIG_HOME");
    const char* h = std::getenv("HOME");
    if (x && *x) return std::filesystem::path(x) / "kdeglobals";
    return std::filesystem::path(h ? h : "") / ".config" / "kdeglobals";
}

bool onKde() {
    const char* d = std::getenv("XDG_CURRENT_DESKTOP");
    return d && std::string(d).find("KDE") != std::string::npos;
}

std::optional<System> readKde() {
    std::ifstream in(kdeglobals());
    if (!in) return std::nullopt;
    std::string section, line;
    std::optional<ImU32> winBg, winFg, viewBg, buttonBg, selBg, accent;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() > 1 && line.front() == '[') {
            section = line.substr(1, line.find(']') - 1);
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (section == "Colors:Window" && key == "BackgroundNormal") winBg = parseRgb(value);
        else if (section == "Colors:Window" && key == "ForegroundNormal") winFg = parseRgb(value);
        else if (section == "Colors:View" && key == "BackgroundNormal") viewBg = parseRgb(value);
        else if (section == "Colors:Button" && key == "BackgroundNormal") buttonBg = parseRgb(value);
        else if (section == "Colors:Selection" && key == "BackgroundNormal") selBg = parseRgb(value);
        else if (section == "General" && key == "AccentColor") accent = parseRgb(value);
    }
    if (!winBg || !winFg) return std::nullopt;
    System s;
    s.known = true;
    s.kde = true;
    s.dark = lum(*winBg) < 0.25f;
    ImU32 card = *winBg;
    for (auto c : {viewBg, buttonBg})
        if (c && lum(*c) > lum(card)) card = *c;
    if (contrast(card, *winBg) < 1.06f) card = mix(*winBg, s.dark ? kWhite : kBlack, s.dark ? 0.05f : 0.03f);
    s.accent = accent ? accent : selBg;
    const ImU32 a = s.accent.value_or(col::rgb(0x3daee9));
    s.full = Seed{*winBg, card, *winFg, a, mix(a, s.dark ? kWhite : kBlack, 0.2f)};
    s.source = "your KDE Plasma colour scheme";
    return s;
}

class Portal {
public:
    std::optional<System> read() {
        if (failed_) return std::nullopt;
        if (!bus_.isOpen() && !bus_.open()) {
            failed_ = true;
            return std::nullopt;
        }
        auto value = [&](const char* key) -> std::optional<dbus::Message> {
            const std::vector<dbus::Value> args = {dbus::Value::s("org.freedesktop.appearance"), dbus::Value::s(key)};
            const int timeout = started_ ? 300 : 1500;
            if (!oldPortal_) {
                if (auto r = bus_.call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                       "org.freedesktop.portal.Settings", "ReadOne", args, timeout))
                    return r;
                if (started_) return std::nullopt;
            }
            auto r = bus_.call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                               "org.freedesktop.portal.Settings", "Read", args, timeout);
            if (r && !started_) oldPortal_ = true;
            return r;
        };
        const auto scheme = value("color-scheme");
        if (!scheme) {
            if (!started_ || ++misses_ >= 3) failed_ = true;
            return std::nullopt;
        }
        started_ = true;
        misses_ = 0;
        System s;
        s.known = true;
        const uint32_t v = scheme->body.empty() ? 0 : uint32_t(scheme->body[0].num);
        s.dark = v == 1;
        if (const auto acc = value("accent-color"); acc && acc->body.size() >= 3) {
            const double r = acc->body[0].dbl, g = acc->body[1].dbl, b = acc->body[2].dbl;
            if (r >= 0 && r <= 1 && g >= 0 && g <= 1 && b >= 0 && b <= 1) s.accent = make(float(r), float(g), float(b));
        }
        s.source = v == 1 ? "your desktop's dark setting" : v == 2 ? "your desktop's light setting"
                                                         : "light, as your desktop has no light or dark preference";
        return s;
    }

private:
    dbus::Connection bus_;
    bool failed_ = false;
    bool started_ = false;
    bool oldPortal_ = false;
    int misses_ = 0;
};

struct State {
    std::string theme, accent;
    bool applied = false;
    System system;
    Clock::time_point nextPoll{};
    std::filesystem::file_time_type kdeTime{};
    Portal portal;
    std::string source;
};

State& state() {
    static State s;
    return s;
}

System pollSystem(State& st) {
    if (onKde()) {
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(kdeglobals(), ec);
        if (!ec && st.system.kde && t == st.kdeTime) return st.system;
        if (!ec) {
            st.kdeTime = t;
            if (auto k = readKde()) return *k;
        }
    }
    if (auto p = st.portal.read()) return *p;
    return st.system.known ? st.system : System{};
}

Seed seedFor(const std::string& theme, const System& sys) {
    if (theme == "light") return {col::rgb(0xeef2f7), col::rgb(0xffffff), col::rgb(0x0f1a2e), col::rgb(0x06b6d4), col::rgb(0x10b981)};
    if (theme == "black") return {col::rgb(0x000000), col::rgb(0x0b0d10), col::rgb(0xe8edf2), col::rgb(0x22d3ee), col::rgb(0x34d399)};
    if (theme == "system") {
        if (sys.full) return *sys.full;
        const ImU32 a = sys.accent.value_or(col::rgb(0x3584e4));
        if (sys.known && !sys.dark)
            return {col::rgb(0xf6f6f7), col::rgb(0xffffff), col::rgb(0x1e1e24), a, mix(a, kBlack, 0.2f)};
        if (sys.known)
            return {col::rgb(0x1e1e20), col::rgb(0x2a2a2e), col::rgb(0xf2f2f4), a, mix(a, kWhite, 0.2f)};
    }
    return {col::rgb(0x0a1222), col::rgb(0x111c33), col::rgb(0xe6f0ff), col::rgb(0x22d3ee), col::rgb(0x34d399)};
}

}

const std::vector<ThemeOption>& themeOptions() {
    static const std::vector<ThemeOption> v = {
        {"liquidframes", "LiquidFrames"}, {"light", "Light"}, {"black", "Black"}, {"system", "Match system"}};
    return v;
}

const std::vector<AccentOption>& accentOptions() {
    static const std::vector<AccentOption> v = {
        {"auto", "Theme's own", 0, 0},
        {"cyan", "Cyan and teal", col::rgb(0x22d3ee), col::rgb(0x34d399)},
        {"blue", "Blue", col::rgb(0x3b82f6), col::rgb(0x06b6d4)},
        {"green", "Green", col::rgb(0x22c55e), col::rgb(0x84cc16)},
        {"orange", "Orange", col::rgb(0xf97316), col::rgb(0xf59e0b)},
        {"pink", "Pink", col::rgb(0xec4899), col::rgb(0xf43f5e)},
        {"red", "Red", col::rgb(0xef4444), col::rgb(0xf97316)},
        {"grey", "Grey", col::rgb(0x94a3b8), col::rgb(0xcbd5e1)},
    };
    return v;
}

ImU32 accentPreview(const std::string& accent) {
    if (const auto* a = findAccent(accent); a && a->a) return a->a;
    return col::accent;
}

std::string systemThemeSource() { return state().source; }

uint32_t backgroundPixel() {
    return ((col::bg & 255u) << 16) | (col::bg & 0xff00u) | ((col::bg >> 16) & 255u);
}

bool updateTheme(const std::string& themeIn, const std::string& accentIn) {
    State& st = state();
    const auto now = Clock::now();
    bool systemChanged = false;
    if (themeIn == "system" && now >= st.nextPoll) {
        st.nextPoll = now + std::chrono::milliseconds(1500);
        System sys = pollSystem(st);
        const auto key = [](const System& x) {
            return std::make_tuple(x.known, x.kde, x.dark, x.full.has_value() ? x.full->bg : 0u, x.full.has_value() ? x.full->card : 0u,
                                   x.full.has_value() ? x.full->text : 0u, x.accent.value_or(0u));
        };
        systemChanged = key(sys) != key(st.system);
        st.system = std::move(sys);
    }
    if (st.applied && themeIn == st.theme && accentIn == st.accent && !systemChanged) return false;
    st.theme = themeIn;
    st.accent = accentIn;
    st.applied = true;
    const AccentOption* acc = findAccent(accentIn);
    const bool ownAccent = !acc || !acc->a;
    if ((themeIn == "liquidframes" || themeIn.empty()) && ownAccent) {
        classic();
    } else {
        Seed s = seedFor(themeIn, st.system);
        if (!ownAccent) {
            s.a = acc->a;
            s.b = acc->b;
        }
        derive(s);
    }
    st.source = themeIn != "system" ? std::string() : st.system.known ? st.system.source : "the LiquidFrames colours, as no desktop setting was found";
    applyColors();
    return true;
}

}
