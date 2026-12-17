// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace liquidframes::dbus {

struct Value {
    char type = 's';
    std::string str;
    int64_t num = 0;
    double dbl = 0;
    static Value s(std::string v) { return {'s', std::move(v), 0, 0}; }
    static Value o(std::string v) { return {'o', std::move(v), 0, 0}; }
    static Value i(int32_t v) { return {'i', {}, v, 0}; }
    static Value u(uint32_t v) { return {'u', {}, v, 0}; }
    static Value b(bool v) { return {'b', {}, v ? 1 : 0, 0}; }
    static Value d(double v) { return {'d', {}, 0, v}; }
};

struct Message {
    uint8_t type = 0;
    uint32_t serial = 0, replySerial = 0;
    std::string path, interface, member, errorName, destination, sender, signature;
    std::vector<Value> body;
};

class Connection {
public:
    bool open();
    ~Connection();
    bool isOpen() const { return fd_ >= 0; }
    int fd() const { return fd_; }

    std::optional<Message> call(const std::string& dest, const std::string& path, const std::string& iface,
                                const std::string& member, const std::vector<Value>& args, int timeoutMs = 1000);
    bool requestName(const std::string& name);
    bool nameHasOwner(const std::string& name);

    std::vector<Message> pending();
    void reply(const Message& call);

private:
    bool send(const Message& m);
    bool readMessage(Message& out, int timeoutMs);
    bool fill(size_t need, int timeoutMs);

    int fd_ = -1;
    uint32_t serial_ = 0;
    std::vector<uint8_t> in_;
    std::vector<Message> queued_;
};

}
