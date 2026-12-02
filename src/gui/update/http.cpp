// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "update/http.hpp"

#include <dlfcn.h>

#include <cstdio>

namespace liquidframes::update {

namespace {

using CurlInit = void* (*)();
using CurlSetopt = int (*)(void*, int, ...);
using CurlPerform = int (*)(void*);
using CurlCleanup = void (*)(void*);
using CurlInfo = int (*)(void*, int, ...);

struct Curl {
    CurlInit init = nullptr;
    CurlSetopt setopt = nullptr;
    CurlPerform perform = nullptr;
    CurlCleanup cleanup = nullptr;
    CurlInfo info = nullptr;
    bool ok() const { return init && setopt && perform && cleanup && info; }
};

const Curl& curl() {
    static const Curl c = [] {
        Curl k;
        void* lib = dlopen("libcurl.so.4", RTLD_NOW | RTLD_LOCAL);
        if (!lib) lib = dlopen("libcurl-gnutls.so.4", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return k;
        k.init = reinterpret_cast<CurlInit>(dlsym(lib, "curl_easy_init"));
        k.setopt = reinterpret_cast<CurlSetopt>(dlsym(lib, "curl_easy_setopt"));
        k.perform = reinterpret_cast<CurlPerform>(dlsym(lib, "curl_easy_perform"));
        k.cleanup = reinterpret_cast<CurlCleanup>(dlsym(lib, "curl_easy_cleanup"));
        k.info = reinterpret_cast<CurlInfo>(dlsym(lib, "curl_easy_getinfo"));
        return k;
    }();
    return c;
}

struct Sink {
    std::string* body = nullptr;
    std::FILE* file = nullptr;
    size_t max = 0, got = 0;
    const std::function<void(uint64_t, uint64_t)>* progress = nullptr;
};

size_t write(char* data, size_t size, size_t count, void* user) {
    auto* s = static_cast<Sink*>(user);
    const size_t n = size * count;
    if (s->got + n > s->max) return 0;
    s->got += n;
    if (s->body) s->body->append(data, n);
    else if (std::fwrite(data, 1, n, s->file) != n) return 0;
    return n;
}

int xfer(void* user, int64_t total, int64_t done, int64_t, int64_t) {
    auto* s = static_cast<Sink*>(user);
    if (s->progress && *s->progress) (*s->progress)(uint64_t(done), uint64_t(total));
    return 0;
}

bool run(const std::string& url, Sink& sink, long timeout, std::string& error) {
    if (url.rfind("https://", 0) != 0) { error = "only HTTPS addresses are used"; return false; }
    const Curl& c = curl();
    if (!c.ok()) { error = "libcurl is not installed"; return false; }
    void* h = c.init();
    if (!h) { error = "libcurl could not start"; return false; }
    c.setopt(h, 10002, url.c_str());
    c.setopt(h, 181, long(2));
    c.setopt(h, 10318, "https");
    c.setopt(h, 52, long(0));
    c.setopt(h, 99, long(1));
    c.setopt(h, 78, long(5));
    c.setopt(h, 13, timeout);
    c.setopt(h, 30117, int64_t(sink.max));
    c.setopt(h, 20011, &write);
    c.setopt(h, 10001, &sink);
    if (sink.progress) {
        c.setopt(h, 20219, &xfer);
        c.setopt(h, 10057, &sink);
        c.setopt(h, 43, long(0));
    }
    const int r = c.perform(h);
    long code = 0;
    c.info(h, 0x200002, &code);
    c.cleanup(h);
    if (r != 0) { error = "the server could not be reached (" + std::to_string(r) + ")"; return false; }
    if (code != 200) { error = "the server answered " + std::to_string(code); return false; }
    return true;
}

}

bool httpGet(const std::string& url, std::string& body, size_t maxBytes, std::string& error) {
    Sink s;
    s.body = &body;
    s.max = maxBytes;
    return run(url, s, 10, error);
}

bool httpDownload(const std::string& url, const std::filesystem::path& file, size_t maxBytes,
                  const std::function<void(uint64_t, uint64_t)>& progress, std::string& error) {
    std::FILE* f = std::fopen(file.c_str(), "wb");
    if (!f) { error = "cannot write " + file.string(); return false; }
    Sink s;
    s.file = f;
    s.max = maxBytes;
    s.progress = &progress;
    const bool ok = run(url, s, 600, error);
    if (std::fclose(f) != 0 && ok) { error = "cannot write " + file.string(); return false; }
    return ok;
}

}
