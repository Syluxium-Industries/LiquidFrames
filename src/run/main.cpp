// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <vector>

namespace {

constexpr char kMagic[8] = {'L', 'F', 'R', 'U', 'N', '0', '0', '1'};

struct Trailer {
    char magic[8];
    uint64_t offset;
    uint64_t size;
    uint64_t checksum;
};

uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}
constexpr uint64_t kFnvStart = 0xcbf29ce484222325ull;

std::string g_cleanup;
void removeTree(const std::string& path);

[[noreturn]] void die(const std::string& msg) {
    if (!g_cleanup.empty()) removeTree(g_cleanup);
    std::fprintf(stderr, "LiquidFrames: %s\n", msg.c_str());
    std::exit(1);
}

bool readAll(int fd, void* buf, size_t n) {
    auto* p = static_cast<char*>(buf);
    while (n) {
        const ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        p += r;
        n -= size_t(r);
    }
    return true;
}
bool writeAll(int fd, const void* buf, size_t n) {
    const auto* p = static_cast<const char*>(buf);
    while (n) {
        const ssize_t r = write(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        p += r;
        n -= size_t(r);
    }
    return true;
}

void mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i)
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
}

void removeTree(const std::string& path) {
    if (DIR* d = opendir(path.c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            const std::string p = path + "/" + n;
            struct stat st;
            if (lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) removeTree(p);
            else unlink(p.c_str());
        }
        closedir(d);
    }
    rmdir(path.c_str());
}

std::string selfPath() {
    char buf[4096];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) die("can't find my own file");
    return std::string(buf, size_t(n));
}

void collect(const std::string& root, const std::string& rel, std::vector<std::string>& files) {
    DIR* d = opendir((root + "/" + rel).c_str());
    if (!d) die("can't read " + root + "/" + rel);
    std::vector<std::string> names;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n != "." && n != "..") names.push_back(n);
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    for (const auto& n : names) {
        const std::string r = rel.empty() ? n : rel + "/" + n;
        struct stat st;
        if (lstat((root + "/" + r).c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) collect(root, r, files);
        else if (S_ISREG(st.st_mode)) files.push_back(r);
    }
}

int pack(const std::string& dir, const std::string& out) {
    std::vector<std::string> files;
    collect(dir, "", files);
    const int o = open(out.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (o < 0) die("can't write " + out);
    {
        const int s = open(selfPath().c_str(), O_RDONLY);
        if (s < 0) die("can't read myself");
        char buf[65536];
        ssize_t n;
        while ((n = read(s, buf, sizeof buf)) > 0) writeAll(o, buf, size_t(n));
        close(s);
    }
    const off_t offset = lseek(o, 0, SEEK_CUR);
    uint64_t sum = kFnvStart, size = 0;
    auto emit = [&](const void* p, size_t n) {
        if (!writeAll(o, p, n)) die("write failed");
        sum = fnv(sum, p, n);
        size += n;
    };
    for (const auto& f : files) {
        const std::string full = dir + "/" + f;
        struct stat st;
        stat(full.c_str(), &st);
        const uint32_t len = uint32_t(f.size()), mode = uint32_t(st.st_mode & 0777);
        const uint64_t bytes = uint64_t(st.st_size);
        emit(&len, 4);
        emit(f.data(), f.size());
        emit(&mode, 4);
        emit(&bytes, 8);
        const int in = open(full.c_str(), O_RDONLY);
        if (in < 0) die("can't read " + full);
        std::vector<char> buf(static_cast<size_t>(bytes));
        if (bytes && !readAll(in, buf.data(), buf.size())) die("can't read " + full);
        close(in);
        emit(buf.data(), buf.size());
    }
    const uint32_t end = 0;
    emit(&end, 4);
    Trailer t{};
    std::memcpy(t.magic, kMagic, 8);
    t.offset = uint64_t(offset);
    t.size = size;
    t.checksum = sum;
    writeAll(o, &t, sizeof t);
    close(o);
    std::printf("packed %zu files (%llu bytes) into %s\n", files.size(), (unsigned long long)size, out.c_str());
    return 0;
}

void unpack(const std::string& self, const Trailer& t, const std::string& target) {
    const int s = open(self.c_str(), O_RDONLY);
    if (s < 0) die("can't read " + self);
    if (lseek(s, off_t(t.offset), SEEK_SET) < 0) die("damaged file");
    uint64_t sum = kFnvStart, left = t.size;
    auto take = [&](void* p, size_t n) {
        if (n > left || !readAll(s, p, n)) die("the download is damaged (truncated); please download it again");
        sum = fnv(sum, p, n);
        left -= n;
    };
    mkdirs(target);
    for (;;) {
        uint32_t len = 0;
        take(&len, 4);
        if (len == 0) break;
        if (len > 4096) die("the download is damaged; please download it again");
        std::string path(len, '\0');
        take(path.data(), len);
        if (path[0] == '/' || path.find("..") != std::string::npos) die("the download is damaged; please download it again");
        uint32_t mode = 0;
        uint64_t bytes = 0;
        take(&mode, 4);
        take(&bytes, 8);
        const std::string full = target + "/" + path;
        const size_t slash = full.rfind('/');
        mkdirs(full.substr(0, slash));
        const int o = open(full.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode & 0777);
        if (o < 0) die("can't write " + full);
        std::vector<char> buf(65536);
        while (bytes) {
            const size_t n = size_t(std::min<uint64_t>(bytes, buf.size()));
            take(buf.data(), n);
            if (!writeAll(o, buf.data(), n)) die("can't write " + full + " (disk full?)");
            bytes -= n;
        }
        close(o);
        chmod(full.c_str(), mode & 0777);
    }
    close(s);
    if (sum != t.checksum) die("the download is damaged (checksum mismatch); please download it again");
}

std::string cacheRoot() {
    if (const char* c = std::getenv("XDG_CACHE_HOME"); c && *c) return std::string(c) + "/liquidframes";
    const char* home = std::getenv("HOME");
    if (!home || !*home) die("HOME is not set");
    return std::string(home) + "/.cache/liquidframes";
}

}

int main(int argc, char** argv) {
    if (argc == 4 && std::strcmp(argv[1], "--pack") == 0) return pack(argv[2], argv[3]);

    const std::string self = selfPath();
    Trailer t{};
    {
        const int s = open(self.c_str(), O_RDONLY);
        if (s < 0) die("can't read " + self);
        const off_t end = lseek(s, 0, SEEK_END);
        if (end < off_t(sizeof t) || lseek(s, end - off_t(sizeof t), SEEK_SET) < 0 || !readAll(s, &t, sizeof t))
            die("can't read " + self);
        close(s);
        if (std::memcmp(t.magic, kMagic, 8) != 0) {
            if (self.ends_with("/liquidframes-run")) die("this is the bare launcher (build time: liquidframes-run --pack DIR OUT)");
            die("this file is incomplete or damaged; please download it again");
        }
        if (t.offset + t.size + sizeof t > uint64_t(end)) die("this file is incomplete or damaged; please download it again");
    }

    if (argc == 3 && std::strcmp(argv[1], "--extract") == 0) {
        unpack(self, t, argv[2]);
        std::printf("unpacked into %s\n", argv[2]);
        return 0;
    }

    char id[32];
    std::snprintf(id, sizeof id, "run-%016llx", (unsigned long long)t.checksum);
    const std::string root = cacheRoot();
    const std::string dir = root + "/" + id;
    struct stat st;
    if (stat((dir + "/.complete").c_str(), &st) != 0) {
        const std::string tmp = dir + ".tmp-" + std::to_string(getpid());
        removeTree(tmp);
        g_cleanup = tmp;
        unpack(self, t, tmp);
        g_cleanup.clear();
        const int f = open((tmp + "/.complete").c_str(), O_WRONLY | O_CREAT, 0644);
        if (f >= 0) close(f);
        if (rename(tmp.c_str(), dir.c_str()) != 0) removeTree(tmp);
        if (DIR* d = opendir(root.c_str())) {
            while (dirent* e = readdir(d)) {
                const std::string n = e->d_name;
                if (n.rfind("run-", 0) == 0 && n != id) removeTree(root + "/" + n);
            }
            closedir(d);
        }
    }

    setenv("LIQUIDFRAMES_RUN", self.c_str(), 1);
    std::vector<char*> args;
    std::string exe;
    int first = 1;
    if (argc > 1 && std::strcmp(argv[1], "cli") == 0) {
        exe = dir + "/bin/liquidframes-cli";
        first = 2;
    } else if (argc > 1 && std::strcmp(argv[1], "--install") == 0) {
        exe = dir + "/install.sh";
        first = 2;
    } else {
        exe = dir + "/bin/liquidframes";
    }
    args.push_back(exe.data());
    for (int i = first; i < argc; ++i) args.push_back(argv[i]);
    args.push_back(nullptr);
    execv(exe.c_str(), args.data());
    die("can't start " + exe + ": " + std::strerror(errno));
}
