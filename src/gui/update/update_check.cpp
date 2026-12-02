// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "update/update_check.hpp"

#include "common/paths.hpp"
#include "update/http.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>
#include <memory>
#include <sstream>
#include <system_error>

namespace liquidframes::update {

namespace {

constexpr const char* kUrl = "https://liquidframes.syluxium.com/latest.json";
constexpr int64_t kDay = 24 * 60 * 60;
constexpr size_t kMaxBytes = 1 << 20;

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    const Json& operator[](const std::string& k) const {
        static const Json none{};
        for (const auto& e : o)
            if (e.first == k) return e.second;
        return none;
    }
    std::string str() const { return type == String ? s : std::string(); }
    std::vector<std::string> strings() const {
        std::vector<std::string> v;
        for (const auto& e : a)
            if (e.type == String) v.push_back(e.s);
        return v;
    }
};

class Parser {
public:
    explicit Parser(const std::string& t) : t_(t) {}
    bool parse(Json& out) {
        if (!value(out, 0)) return false;
        space();
        return i_ == t_.size();
    }

private:
    void space() {
        while (i_ < t_.size() && std::isspace(static_cast<unsigned char>(t_[i_]))) ++i_;
    }
    bool literal(const char* w) {
        size_t n = 0;
        while (w[n]) ++n;
        if (t_.compare(i_, n, w) != 0) return false;
        i_ += n;
        return true;
    }
    static void utf8(std::string& s, uint32_t c) {
        if (c < 0x80) s += char(c);
        else if (c < 0x800) { s += char(0xc0 | (c >> 6)); s += char(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { s += char(0xe0 | (c >> 12)); s += char(0x80 | ((c >> 6) & 0x3f)); s += char(0x80 | (c & 0x3f)); }
        else { s += char(0xf0 | (c >> 18)); s += char(0x80 | ((c >> 12) & 0x3f)); s += char(0x80 | ((c >> 6) & 0x3f)); s += char(0x80 | (c & 0x3f)); }
    }
    bool hex4(uint32_t& c) {
        if (i_ + 4 > t_.size()) return false;
        c = 0;
        for (int k = 0; k < 4; ++k) {
            const char h = t_[i_++];
            c <<= 4;
            if (h >= '0' && h <= '9') c |= uint32_t(h - '0');
            else if (h >= 'a' && h <= 'f') c |= uint32_t(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') c |= uint32_t(h - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string& s) {
        if (t_[i_] != '"') return false;
        ++i_;
        while (i_ < t_.size()) {
            const char c = t_[i_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c != '\\') { s += c; continue; }
            if (i_ >= t_.size()) return false;
            const char e = t_[i_++];
            switch (e) {
                case '"': s += '"'; break;
                case '\\': s += '\\'; break;
                case '/': s += '/'; break;
                case 'b': s += '\b'; break;
                case 'f': s += '\f'; break;
                case 'n': s += '\n'; break;
                case 'r': s += '\r'; break;
                case 't': s += '\t'; break;
                case 'u': {
                    uint32_t c1 = 0;
                    if (!hex4(c1)) return false;
                    if (c1 >= 0xd800 && c1 < 0xdc00 && t_.compare(i_, 2, "\\u") == 0) {
                        i_ += 2;
                        uint32_t c2 = 0;
                        if (!hex4(c2) || c2 < 0xdc00 || c2 >= 0xe000) return false;
                        c1 = 0x10000 + ((c1 - 0xd800) << 10) + (c2 - 0xdc00);
                    }
                    utf8(s, c1);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool value(Json& v, int depth) {
        if (depth > 32) return false;
        space();
        if (i_ >= t_.size()) return false;
        const char c = t_[i_];
        if (c == '{') {
            v.type = Json::Object;
            ++i_;
            space();
            if (i_ < t_.size() && t_[i_] == '}') { ++i_; return true; }
            for (;;) {
                space();
                std::string k;
                if (i_ >= t_.size() || !string(k)) return false;
                space();
                if (i_ >= t_.size() || t_[i_++] != ':') return false;
                Json e;
                if (!value(e, depth + 1)) return false;
                v.o.emplace_back(std::move(k), std::move(e));
                space();
                if (i_ >= t_.size()) return false;
                if (t_[i_] == ',') { ++i_; continue; }
                if (t_[i_] == '}') { ++i_; return true; }
                return false;
            }
        }
        if (c == '[') {
            v.type = Json::Array;
            ++i_;
            space();
            if (i_ < t_.size() && t_[i_] == ']') { ++i_; return true; }
            for (;;) {
                Json e;
                if (!value(e, depth + 1)) return false;
                v.a.push_back(std::move(e));
                space();
                if (i_ >= t_.size()) return false;
                if (t_[i_] == ',') { ++i_; continue; }
                if (t_[i_] == ']') { ++i_; return true; }
                return false;
            }
        }
        if (c == '"') { v.type = Json::String; return string(v.s); }
        if (literal("true")) { v.type = Json::Bool; v.b = true; return true; }
        if (literal("false")) { v.type = Json::Bool; return true; }
        if (literal("null")) return true;
        const char* start = t_.c_str() + i_;
        char* end = nullptr;
        v.n = std::strtod(start, &end);
        if (end == start) return false;
        v.type = Json::Number;
        i_ += size_t(end - start);
        return true;
    }

    const std::string& t_;
    size_t i_ = 0;
};

std::vector<long> parts(const std::string& v) {
    std::vector<long> p;
    std::stringstream ss(v);
    std::string x;
    while (std::getline(ss, x, '.')) p.push_back(std::strtol(x.c_str(), nullptr, 10));
    return p;
}

Release release(const Json& j) {
    Release r;
    r.version = j["version"].str();
    r.date = j["date"].str();
    r.title = j["title"].str();
    r.summary = j["summary"].str();
    r.updated = j["updated"].str();
    r.url = j["url"].str();
    const Json& c = j["changes"];
    r.added = c["new"].strings();
    r.improved = c["improved"].strings();
    r.fixed = c["fixed"].strings();
    r.notes = c["notes"].strings();
    return r;
}

bool trustedLink(const std::string& u) {
    return u.rfind("https://liquidframes.syluxium.com/", 0) == 0 || u.rfind("https://github.com/", 0) == 0;
}

std::filesystem::path cacheFile() { return cacheDir() / "latest.json"; }

}

int compareVersions(const std::string& a, const std::string& b) {
    const auto pa = parts(a), pb = parts(b);
    for (size_t i = 0; i < std::max(pa.size(), pb.size()); ++i) {
        const long x = i < pa.size() ? pa[i] : 0, y = i < pb.size() ? pb[i] : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

std::optional<Latest> evaluate(const std::string& text, const std::string& installed, int installedRev, bool arm,
                               std::string* error) {
    Json root;
    if (!Parser(text).parse(root) || root.type != Json::Object) {
        if (error) *error = "the update information could not be read";
        return std::nullopt;
    }
    const int schema = int(root["schema"].n);
    if (root["schema"].type != Json::Number || schema < 1 || schema > 1) {
        if (error) *error = "the update information needs a newer LiquidFrames";
        return std::nullopt;
    }
    Latest l;
    if (arm) {
        const Json& a = root["arm"];
        l.version = a["version"].str();
        l.channel = a["channel"].str();
        l.download = a["download"].str();
        l.url = l.download;
    } else {
        const Json& j = root["latest"];
        l.version = j["version"].str();
        l.download = j["download"].str();
        l.url = j["url"].str();
        l.title = j["title"].str();
        l.summary = j["summary"].str();
        l.rev = j["rev"].type == Json::Number ? int(j["rev"].n) : 1;
        for (const auto& [kind, f] : j["files"].o) {
            FileEntry e{f["name"].str(), f["url"].str(), f["sha256"].str(), f["sig"].str()};
            if (!e.url.empty() && !e.sha256.empty()) l.files[kind] = e;
        }
        for (const auto& r : root["releases"].a) {
            Release rel = release(r);
            if (!rel.version.empty() && compareVersions(rel.version, installed) > 0) l.newer.push_back(std::move(rel));
        }
    }
    if (l.version.empty()) {
        if (error) *error = "the update information has no version";
        return std::nullopt;
    }
    if (!trustedLink(l.download)) l.download = "https://liquidframes.syluxium.com/download/";
    if (!trustedLink(l.url)) l.url = l.download;
    const int cmp = compareVersions(l.version, installed);
    if (cmp < 0 || (cmp == 0 && (arm || l.rev <= installedRev))) l.version.clear();
    return l;
}

Checker::Checker(std::string installed, int installedRev, bool arm)
    : installed_(std::move(installed)), installedRev_(installedRev), arm_(arm) {}

Checker::~Checker() {
    if (worker_.joinable()) worker_.join();
}

void Checker::start(bool force) {
    if (busy_.exchange(true)) return;
    if (worker_.joinable()) worker_.join();
    {
        std::lock_guard g(lock_);
        state_ = State::Checking;
    }
    worker_ = std::thread([this, force] {
        run(force);
        busy_ = false;
    });
}

void Checker::run(bool force) {
    std::string body, err;
    int64_t when = 0;
    {
        std::ifstream f(cacheFile(), std::ios::binary);
        std::string first;
        if (f && std::getline(f, first)) {
            when = std::strtoll(first.c_str(), nullptr, 10);
            std::stringstream rest;
            rest << f.rdbuf();
            body = rest.str();
        }
    }
    const int64_t now = int64_t(std::time(nullptr));
    bool fetched = false;
    if (force || body.empty() || now - when >= kDay || when > now) {
        std::string fresh;
        if (httpGet(kUrl, fresh, kMaxBytes, err)) {
            body = std::move(fresh);
            when = now;
            fetched = true;
        } else if (force || body.empty()) {
            std::lock_guard g(lock_);
            state_ = State::Failed;
            error_ = err;
            return;
        }
    }
    std::string why;
    auto l = evaluate(body, installed_, installedRev_, arm_, &why);
    if (fetched && l) {
        std::error_code ec;
        std::filesystem::create_directories(cacheFile().parent_path(), ec);
        std::ofstream o(cacheFile(), std::ios::binary | std::ios::trunc);
        o << when << "\n" << body;
    }
    std::lock_guard g(lock_);
    lastCheck_ = when;
    if (!l) {
        state_ = State::Failed;
        error_ = why;
        return;
    }
    latest_ = *l;
    state_ = latest_.version.empty() ? State::UpToDate : State::Available;
    error_.clear();
}

State Checker::state() const {
    std::lock_guard g(lock_);
    return state_;
}

Latest Checker::latest() const {
    std::lock_guard g(lock_);
    return latest_;
}

std::string Checker::error() const {
    std::lock_guard g(lock_);
    return error_;
}

int64_t Checker::lastCheck() const {
    std::lock_guard g(lock_);
    return lastCheck_;
}

}
