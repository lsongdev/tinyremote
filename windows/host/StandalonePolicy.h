#pragma once

// Pure policy/state; the Windows host supplies CNG-generated keys and a
// monotonic clock. Callers serialize access with the host mutex.
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace tv::standalone {

inline bool validToken(std::string_view value) {
    if (value.size() < 32 || value.size() > 256) return false;
    for (unsigned char c : value) {
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
            !(c >= '0' && c <= '9') && c != '-' && c != '_') return false;
    }
    return true;
}

inline bool privateIPv4(std::string_view value) {
    std::array<unsigned, 4> values{};
    for (size_t i = 0; i < values.size(); ++i) {
        auto pos = value.find('.');
        if ((i == 3) != (pos == value.npos)) return false;
        auto part = value.substr(0, pos);
        if (part.empty() || part.size() > 3 || (part.size() > 1 && part[0] == '0')) return false;
        unsigned n = 0;
        for (char c : part) {
            if (c < '0' || c > '9') return false;
            n = n * 10 + unsigned(c - '0');
        }
        if (n > 255) return false;
        values[i] = n;
        if (pos != value.npos) value.remove_prefix(pos + 1);
    }
    return values[0] == 127 || values[0] == 10 ||
        (values[0] == 172 && values[1] >= 16 && values[1] <= 31) ||
        (values[0] == 192 && values[1] == 168) ||
        (values[0] == 100 && values[1] >= 64 && values[1] <= 127) ||
        (values[0] == 169 && values[1] == 254);
}

inline bool validPort(std::string_view value, uint16_t& out) {
    if (value.empty()) return false;
    unsigned n = 0;
    for (char c : value) {
        if (c < '0' || c > '9' || n > 6553) return false;
        n = n * 10 + unsigned(c - '0');
        if (n > 65535) return false;
    }
    if (n < 1024) return false;
    out = static_cast<uint16_t>(n);
    return true;
}

inline bool constantTimeEqual(std::string_view a, std::string_view b) {
    size_t diff = a.size() ^ b.size();
    size_t len = a.size() > b.size() ? a.size() : b.size();
    for (size_t i = 0; i < len; ++i) {
        unsigned char av = i < a.size() ? static_cast<unsigned char>(a[i]) : 0;
        unsigned char bv = i < b.size() ? static_cast<unsigned char>(b[i]) : 0;
        diff |= av ^ bv;
    }
    return diff == 0 && !a.empty();
}

inline bool validSessionKey(std::string_view value) {
    if (value.size() != 64) return false;
    for (char c : value) if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f')) return false;
    return true;
}

class Sessions {
    struct Entry { std::string key; uint64_t expires = 0; };
    std::array<Entry, 128> slots_{};
public:
    static constexpr uint64_t ttl = 24 * 60 * 60 * 1000ULL;
    bool issue(std::string key, uint64_t now) {
        if (!validSessionKey(key) || valid(key, now)) return false;
        size_t slot = 0;
        for (size_t i = 1; i < slots_.size(); ++i) {
            if (slots_[i].expires < slots_[slot].expires) slot = i;
        }
        slots_[slot] = {std::move(key), now + ttl};
        return true;
    }
    bool valid(std::string_view key, uint64_t now) const {
        if (!validSessionKey(key)) return false;
        bool found = false;
        for (const auto& slot : slots_) {
            if (slot.expires > now && constantTimeEqual(key, slot.key)) found = true;
        }
        return found;
    }
};

class RateLimit {
    struct Entry { std::string peer; uint64_t start = 0; unsigned count = 0; };
    std::array<Entry, 256> slots_{};
    static constexpr uint64_t window = 60000;
public:
    int retryAfter(std::string_view peer, uint64_t now) const {
        for (auto& item : slots_) {
            if (item.peer == peer && item.count >= 5 && now >= item.start && now - item.start < window)
                return static_cast<int>((window - (now - item.start) + 999) / 1000);
        }
        return 0;
    }
    void failure(std::string_view peer, uint64_t now) {
        size_t slot = slots_.size(), freeSlot = slots_.size(), oldest = 0;
        for (size_t i = 0; i < slots_.size(); ++i) {
            const auto& item = slots_[i];
            if (item.peer == peer) { slot = i; break; }
            if (freeSlot == slots_.size() &&
                (item.peer.empty() || now < item.start || now - item.start >= window)) freeSlot = i;
            if (item.start < slots_[oldest].start) oldest = i;
        }
        if (slot == slots_.size()) slot = freeSlot < slots_.size() ? freeSlot : oldest;
        auto& entry = slots_[slot];
        if (entry.peer != peer || now < entry.start || now - entry.start >= window) {
            entry = {std::string(peer), now, 1};
        } else if (entry.count < 5) {
            ++entry.count;
        }
    }
    void clear(std::string_view peer) {
        for (auto& item : slots_) if (item.peer == peer) item = {};
    }
};

} // namespace tv::standalone
