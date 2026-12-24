#include "StandalonePolicy.h"
#include <cstdio>
#include <cstdlib>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "failure at line %d: %s\n", __LINE__, #c); return 1; } } while (false)
int main() {
    using namespace tv::standalone;
    CHECK(validToken(std::string(8, 'a')));
    CHECK(validToken(std::string(32, 'a')));
    CHECK(validToken(std::string(256, '_')));
    CHECK(!validToken(std::string(7, 'a')) && !validToken(std::string(257, 'a')));
    CHECK(validToken("test@.!+"));
    for (unsigned c = 0; c < 256; ++c) {
        CHECK(validToken(std::string(8, static_cast<char>(c))) == (c >= 0x21 && c <= 0x7e));
    }
    for (auto ip : {"127.0.0.1", "10.0.0.1", "192.168.1.1", "172.31.0.1", "100.64.0.1", "169.254.1.2"})
        CHECK(privateIPv4(ip));
    for (auto ip : {"0.0.0.0", "8.8.8.8", "100.128.0.1", "172.32.0.1", "127.00.0.1", "127.0.0.1.", "::1"})
        CHECK(!privateIPv4(ip));
    uint16_t port = 0;
    CHECK(validPort("7444", port) && port == 7444);
    CHECK(validPort("65535", port) && port == 65535);
    CHECK(!validPort("65536", port) && !validPort("1023", port) && !validPort("7444x", port));
    CHECK(constantTimeEqual("test", "test") && !constantTimeEqual("test", "Test"));
    CHECK(!constantTimeEqual("test", std::string("test\0", 5)));
    Sessions sessions;
    std::string key(64, 'a');
    CHECK(sessions.issue(key, 1000));
    CHECK(!sessions.issue(key, 1000));
    CHECK(sessions.valid(key, 1000 + Sessions::ttl - 1));
    CHECK(!sessions.valid(key, 1000 + Sessions::ttl));
    CHECK(!sessions.valid(std::string(64, 'b'), 1000));
    Sessions restarted;
    CHECK(!restarted.valid(key, 1000));
    Sessions bounded;
    CHECK(bounded.issue(key, 1000));
    for (unsigned i = 0; i < 128; ++i) {
        std::string other(64, 'b');
        static constexpr char hex[] = "0123456789abcdef";
        other[62] = hex[i >> 4];
        other[63] = hex[i & 15];
        CHECK(bounded.issue(other, 1001 + i));
    }
    CHECK(!bounded.valid(key, 1200));
    RateLimit limits;
    for (int i = 0; i < 5; ++i) limits.failure("peer", 1000);
    CHECK(limits.retryAfter("peer", 1000) == 60);
    CHECK(limits.retryAfter("peer", 60999) == 1);
    CHECK(limits.retryAfter("peer", 61000) == 0);
    CHECK(limits.retryAfter("another", 1000) == 0);
    limits.failure("another", 1000);
    CHECK(limits.retryAfter("peer", 1000) == 60);
    limits.clear("peer");
    CHECK(limits.retryAfter("peer", 1000) == 0);
    std::puts("Standalone policy passed");
}
