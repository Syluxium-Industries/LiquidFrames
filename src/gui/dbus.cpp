// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "dbus.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace liquidframes::dbus {

namespace {

struct Writer {
    std::vector<uint8_t> b;
    void align(size_t n) { while (b.size() % n) b.push_back(0); }
    void u8(uint8_t v) { b.push_back(v); }
    void u32(uint32_t v) {
        align(4);
        for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
    }
    void str(const std::string& s) {
        u32(uint32_t(s.size()));
        b.insert(b.end(), s.begin(), s.end());
        b.push_back(0);
    }
    void sig(const std::string& s) {
        u8(uint8_t(s.size()));
        b.insert(b.end(), s.begin(), s.end());
        b.push_back(0);
    }
    void value(const Value& v) {
        switch (v.type) {
            case 's': case 'o': str(v.str); break;
            case 'i': case 'u': u32(uint32_t(v.num)); break;
            case 'b': u32(v.num ? 1u : 0u); break;
            default: break;
        }
    }
};

struct Reader {
    const uint8_t* p;
    size_t n, pos = 0;
    bool ok = true;
    void align(size_t a) { pos = (pos + a - 1) / a * a; }
    uint8_t u8() {
        if (pos >= n) { ok = false; return 0; }
        return p[pos++];
    }
    uint32_t u32() {
        align(4);
        if (pos + 4 > n) { ok = false; return 0; }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= uint32_t(p[pos + i]) << (8 * i);
        pos += 4;
        return v;
    }
    std::string str() {
        const uint32_t len = u32();
        if (!ok || pos + len + 1 > n) { ok = false; return {}; }
        std::string s(reinterpret_cast<const char*>(p + pos), len);
        pos += len + 1;
        return s;
    }
    double f64() {
        align(8);
        if (pos + 8 > n) { ok = false; return 0; }
        double v;
        std::memcpy(&v, p + pos, 8);
        pos += 8;
        return v;
    }
    bool values(const std::string& t, size_t& i, std::vector<Value>& out, int depth = 0) {
        if (i >= t.size() || depth > 8) return false;
        const char c = t[i];
        switch (c) {
            case 's': case 'o': ++i; out.push_back({c, str(), 0, 0}); return ok;
            case 'i': ++i; out.push_back(Value::i(int32_t(u32()))); return ok;
            case 'u': ++i; out.push_back(Value::u(u32())); return ok;
            case 'b': ++i; out.push_back(Value::b(u32() != 0)); return ok;
            case 'd': ++i; out.push_back(Value::d(f64())); return ok;
            case 'v': {
                ++i;
                const std::string inner = sig();
                size_t j = 0;
                while (ok && j < inner.size())
                    if (!values(inner, j, out, depth + 1)) return false;
                return ok;
            }
            case '(': {
                ++i;
                align(8);
                while (ok && i < t.size() && t[i] != ')')
                    if (!values(t, i, out, depth + 1)) return false;
                ++i;
                return ok;
            }
            default: return skip(t, i);
        }
    }
    std::string sig() {
        const uint8_t len = u8();
        if (!ok || pos + len + 1 > n) { ok = false; return {}; }
        std::string s(reinterpret_cast<const char*>(p + pos), len);
        pos += len + 1;
        return s;
    }
    bool skip(const std::string& t, size_t& i) {
        const char c = t[i++];
        switch (c) {
            case 'y': u8(); return ok;
            case 'b': case 'i': case 'u': case 'h': u32(); return ok;
            case 'n': case 'q': align(2); pos += 2; return pos <= n;
            case 'x': case 't': case 'd': align(8); pos += 8; return pos <= n;
            case 's': case 'o': str(); return ok;
            case 'g': sig(); return ok;
            case 'v': {
                const std::string inner = sig();
                size_t j = 0;
                return ok && skip(inner, j);
            }
            case 'a': {
                const uint32_t len = u32();
                const char e = t[i];
                align((e == 'x' || e == 't' || e == 'd' || e == '(' || e == '{') ? 8 : (e == 'n' || e == 'q') ? 2
                      : (e == 'y' || e == 'g' || e == 'v') ? 1 : 4);
                const size_t end = pos + len;
                const size_t start = i;
                size_t after = i;
                {
                    size_t k = i;
                    int depth = 0;
                    do {
                        const char ch = t[k++];
                        if (ch == '(' || ch == '{') ++depth;
                        else if (ch == ')' || ch == '}') --depth;
                        else if (ch == 'a') continue;
                    } while (depth > 0 && k < t.size());
                    after = k;
                }
                pos = end;
                i = after;
                (void)start;
                return pos <= n;
            }
            case '(': case '{': {
                align(8);
                while (i < t.size() && t[i] != ')' && t[i] != '}')
                    if (!skip(t, i)) return false;
                ++i;
                return ok;
            }
            default: return false;
        }
    }
};

Writer header(const Message& m, uint32_t serial, uint32_t bodyLen) {
    Writer w;
    w.u8('l');
    w.u8(m.type);
    w.u8(0);
    w.u8(1);
    w.u32(bodyLen);
    w.u32(serial);
    Writer fields;
    auto field = [&](uint8_t code, char type, const std::string& sv, uint32_t uv) {
        fields.align(8);
        fields.u8(code);
        fields.sig(std::string(1, type));
        if (type == 'u') fields.u32(uv);
        else if (type == 'g') fields.sig(sv);
        else fields.str(sv);
    };
    if (!m.path.empty()) field(1, 'o', m.path, 0);
    if (!m.interface.empty()) field(2, 's', m.interface, 0);
    if (!m.member.empty()) field(3, 's', m.member, 0);
    if (!m.errorName.empty()) field(4, 's', m.errorName, 0);
    if (m.replySerial) field(5, 'u', {}, m.replySerial);
    if (!m.destination.empty()) field(6, 's', m.destination, 0);
    if (!m.signature.empty()) field(8, 'g', m.signature, 0);
    w.u32(uint32_t(fields.b.size()));
    w.align(8);
    w.b.insert(w.b.end(), fields.b.begin(), fields.b.end());
    w.align(8);
    return w;
}

std::string busPath() {
    if (const char* a = std::getenv("DBUS_SESSION_BUS_ADDRESS"); a && *a) {
        std::string addr = a;
        for (size_t start = 0; start < addr.size();) {
            size_t end = addr.find(';', start);
            if (end == std::string::npos) end = addr.size();
            const std::string entry = addr.substr(start, end - start);
            for (const char* key : {"path=", "abstract="}) {
                const size_t k = entry.find(key);
                if (entry.rfind("unix:", 0) == 0 && k != std::string::npos) {
                    std::string v = entry.substr(k + std::strlen(key));
                    v = v.substr(0, v.find(','));
                    return (std::strcmp(key, "abstract=") == 0 ? std::string(1, '\0') : std::string()) + v;
                }
            }
            start = end + 1;
        }
    }
    return "/run/user/" + std::to_string(getuid()) + "/bus";
}

}

bool Connection::open() {
    const std::string path = busPath();
    fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd_ < 0) return false;
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    if (path.size() >= sizeof sa.sun_path) { close(fd_); fd_ = -1; return false; }
    std::memcpy(sa.sun_path, path.data(), path.size());
    const socklen_t len = socklen_t(offsetof(sockaddr_un, sun_path) + path.size() + (path[0] ? 1 : 0));
    if (connect(fd_, reinterpret_cast<sockaddr*>(&sa), len) != 0) { close(fd_); fd_ = -1; return false; }

    char uidHex[32] = {};
    const std::string uid = std::to_string(getuid());
    for (size_t i = 0; i < uid.size(); ++i) std::snprintf(uidHex + 2 * i, 3, "%02x", uid[i]);
    const std::string auth = std::string(1, '\0') + "AUTH EXTERNAL " + uidHex + "\r\n";
    if (write(fd_, auth.data(), auth.size()) != ssize_t(auth.size())) { close(fd_); fd_ = -1; return false; }
    std::string line;
    char c;
    pollfd pf{fd_, POLLIN, 0};
    while (line.size() < 512) {
        if (poll(&pf, 1, 1000) <= 0 || read(fd_, &c, 1) != 1) { close(fd_); fd_ = -1; return false; }
        line.push_back(c);
        if (line.size() >= 2 && line.compare(line.size() - 2, 2, "\r\n") == 0) break;
    }
    if (line.rfind("OK ", 0) != 0) { close(fd_); fd_ = -1; return false; }
    const std::string begin = "BEGIN\r\n";
    if (write(fd_, begin.data(), begin.size()) != ssize_t(begin.size())) { close(fd_); fd_ = -1; return false; }

    if (!call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "Hello", {})) {
        close(fd_);
        fd_ = -1;
        return false;
    }
    return true;
}

Connection::~Connection() {
    if (fd_ >= 0) close(fd_);
}

bool Connection::send(const Message& m) {
    Writer body;
    for (const auto& v : m.body) body.value(v);
    Message h = m;
    h.signature.clear();
    for (const auto& v : m.body) h.signature.push_back(v.type);
    Writer w = header(h, m.serial, uint32_t(body.b.size()));
    w.b.insert(w.b.end(), body.b.begin(), body.b.end());
    size_t off = 0;
    while (off < w.b.size()) {
        const ssize_t r = write(fd_, w.b.data() + off, w.b.size() - off);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            return false;
        }
        off += size_t(r);
    }
    return true;
}

bool Connection::fill(size_t need, int timeoutMs) {
    while (in_.size() < need) {
        pollfd pf{fd_, POLLIN, 0};
        if (poll(&pf, 1, timeoutMs) <= 0) return false;
        uint8_t buf[4096];
        const ssize_t r = read(fd_, buf, sizeof buf);
        if (r <= 0) return false;
        in_.insert(in_.end(), buf, buf + r);
    }
    return true;
}

bool Connection::readMessage(Message& out, int timeoutMs) {
    if (!fill(16, timeoutMs)) return false;
    if (in_[0] != 'l') return false;
    Reader r{in_.data(), in_.size()};
    r.pos = 4;
    const uint32_t bodyLen = r.u32();
    const uint32_t serial = r.u32();
    const uint32_t fieldsLen = r.u32();
    const size_t headerEnd = (16 + fieldsLen + 7) / 8 * 8;
    const size_t total = headerEnd + bodyLen;
    if (!fill(total, timeoutMs)) return false;
    Reader h{in_.data(), headerEnd};
    h.pos = 16;
    Message m;
    m.type = in_[1];
    m.serial = serial;
    while (h.ok && h.pos < 16 + fieldsLen) {
        h.align(8);
        const uint8_t code = h.u8();
        const std::string t = h.sig();
        if (t == "u") {
            const uint32_t v = h.u32();
            if (code == 5) m.replySerial = v;
        } else if (t == "g") {
            const std::string v = h.sig();
            if (code == 8) m.signature = v;
        } else if (t == "s" || t == "o") {
            const std::string v = h.str();
            switch (code) {
                case 1: m.path = v; break;
                case 2: m.interface = v; break;
                case 3: m.member = v; break;
                case 4: m.errorName = v; break;
                case 6: m.destination = v; break;
                case 7: m.sender = v; break;
                default: break;
            }
        } else {
            size_t i = 0;
            h.skip(t, i);
        }
    }
    Reader b{in_.data() + headerEnd, bodyLen};
    for (size_t i = 0; i < m.signature.size() && b.ok;)
        if (!b.values(m.signature, i, m.body)) break;
    in_.erase(in_.begin(), in_.begin() + std::ptrdiff_t(total));
    out = std::move(m);
    return true;
}

std::optional<Message> Connection::call(const std::string& dest, const std::string& path, const std::string& iface,
                                        const std::string& member, const std::vector<Value>& args, int timeoutMs) {
    if (fd_ < 0) return std::nullopt;
    Message m;
    m.type = 1;
    m.serial = ++serial_;
    m.destination = dest;
    m.path = path;
    m.interface = iface;
    m.member = member;
    m.body = args;
    if (!send(m)) return std::nullopt;
    Message in;
    while (readMessage(in, timeoutMs)) {
        if ((in.type == 2 || in.type == 3) && in.replySerial == m.serial)
            return in.type == 2 ? std::optional<Message>(std::move(in)) : std::nullopt;
        if (in.type == 1) queued_.push_back(std::move(in));
    }
    return std::nullopt;
}

bool Connection::requestName(const std::string& name) {
    auto r = call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
                  {Value::s(name), Value::u(4)});
    return r && !r->body.empty() && (r->body[0].num == 1 || r->body[0].num == 4);
}

bool Connection::nameHasOwner(const std::string& name) {
    auto r = call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner",
                  {Value::s(name)});
    return r && !r->body.empty() && r->body[0].num != 0;
}

std::vector<Message> Connection::pending() {
    Message in;
    while (fd_ >= 0 && readMessage(in, 0))
        if (in.type == 1) queued_.push_back(std::move(in));
    std::vector<Message> out;
    out.swap(queued_);
    return out;
}

void Connection::reply(const Message& callMsg) {
    Message r;
    r.type = 2;
    r.serial = ++serial_;
    r.replySerial = callMsg.serial;
    r.destination = callMsg.sender;
    send(r);
}

}
