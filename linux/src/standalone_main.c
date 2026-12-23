#include "host/tr_host.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static volatile sig_atomic_t stop_requested;
static void on_signal(int sig) { (void)sig; stop_requested = 1; }

static void print_help(void) {
    puts("Usage: tailremoted [--listen IPv4] [--port PORT] [--web-root DIR]\n"
         "                   [--token-file FILE | --token TOKEN]\n"
         "Defaults to 127.0.0.1:7444. Set TAILREMOTE_TOKEN or --token-file\n"
         "(preferred) to a random URL-safe token of 32–256 characters.\n"
         "Only loopback or an explicit private IPv4 address is allowed.\n"
         "HTTP signaling requires a trusted encrypted network; never expose\n"
         "this service on the public Internet. Stop with Ctrl-C.");
}

static bool valid_token(const char *value) {
    size_t len = value ? strlen(value) : 0;
    if (len < 32 || len > 256) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = value[i];
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
            !(c >= '0' && c <= '9') && c != '-' && c != '_') return false;
    }
    return true;
}

static bool valid_bind(const char *addr) {
    struct in_addr v4;
    if (inet_pton(AF_INET, addr, &v4) != 1) return false;
    uint32_t ip = ntohl(v4.s_addr);
    return (ip & 0xff000000u) == 0x7f000000u || (ip & 0xff000000u) == 0x0a000000u ||
           (ip & 0xfff00000u) == 0xac100000u || (ip & 0xffff0000u) == 0xc0a80000u ||
           (ip & 0xffc00000u) == 0x64400000u || (ip & 0xffff0000u) == 0xa9fe0000u;
}

static bool parse_port(const char *value, uint16_t *out) {
    if (!value[0]) return false;
    unsigned int n = 0;
    for (const unsigned char *p = (const unsigned char *)value; *p; ++p) {
        if (*p < '0' || *p > '9' || n > 6553) return false;
        n = n * 10 + *p - '0';
        if (n > 65535) return false;
    }
    if (n < 1024) return false;
    *out = (uint16_t)n;
    return true;
}

static bool read_token_file(const char *path, char token[257]) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    /* Bound reads; avoid accepting a prefix of an oversized/malformed file. */
    char buffer[1024];
    size_t n = fread(buffer, 1, sizeof(buffer), f);
    bool ok = feof(f) && !ferror(f) && n > 0 && !memchr(buffer, 0, n);
    fclose(f);
    if (ok) {
        size_t first = 0;
        while (first < n && isspace((unsigned char)buffer[first])) first++;
        while (n > first && isspace((unsigned char)buffer[n - 1])) n--;
        ok = n - first <= 256;
        if (ok) {
            memcpy(token, buffer + first, n - first);
            token[n - first] = '\0';
        }
    }
    explicit_bzero(buffer, sizeof(buffer));
    return ok;
}

static bool valid_web_root(const char *dir) {
    if (!dir || !*dir) return false;
    size_t len = strlen(dir);
    if (len >= 4090) return false;
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/index.html", dir);
    struct stat st;
    return n > 0 && (size_t)n < sizeof(path) && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int main(int argc, char **argv) {
    tr_host_config_t cfg = {.listen_addr = "127.0.0.1", .port = 7444, .direct_mode = true};
    char token[257] = {0};
    bool explicit_token = false;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) { print_help(); return 0; }
        if (i + 1 >= argc) { fprintf(stderr, "Missing option value. See --help.\n"); return 2; }
        const char *value = argv[++i];
        if (strcmp(arg, "--listen") == 0) cfg.listen_addr = value;
        else if (strcmp(arg, "--port") == 0) {
            if (!parse_port(value, &cfg.port)) { fprintf(stderr, "Invalid port.\n"); return 2; }
        } else if (strcmp(arg, "--web-root") == 0) cfg.web_dir = value;
        else if (strcmp(arg, "--token") == 0 || strcmp(arg, "--token-file") == 0) {
            if (explicit_token) { fprintf(stderr, "Choose one token source.\n"); return 2; }
            explicit_token = true;
            if (strcmp(arg, "--token-file") == 0) {
                if (!read_token_file(value, token)) { fprintf(stderr, "Unable to read token file.\n"); return 2; }
            } else {
                if (!valid_token(value)) { fprintf(stderr, "A URL-safe token of 32–256 characters is required.\n"); return 2; }
                memcpy(token, value, strlen(value) + 1);
            }
        } else { fprintf(stderr, "Unknown option. See --help.\n"); return 2; }
    }

    if (!explicit_token) {
        const char *env = getenv("TAILREMOTE_TOKEN");
        if (valid_token(env)) memcpy(token, env, strlen(env) + 1);
    }
    unsetenv("TAILREMOTE_TOKEN");
    if (!valid_token(token)) {
        fprintf(stderr, "A URL-safe token of 32–256 characters is required.\n"); return 2;
    }
    if (!valid_bind(cfg.listen_addr)) {
        fprintf(stderr, "Use loopback or an explicit private IPv4 address.\n"); return 2;
    }
#ifndef TAILREMOTE_EMBED_WEB
    if (!cfg.web_dir) cfg.web_dir = "web";
#endif
    if (cfg.web_dir && !valid_web_root(cfg.web_dir)) {
        fprintf(stderr, "Web assets missing; specify --web-root /path/to/web.\n"); return 2;
    }
    cfg.direct_token = token;

    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa = {0};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    tr_host_t *host = tr_host_create(&cfg);
    explicit_bzero(token, sizeof(token));
    if (!host) { fprintf(stderr, "Failed to initialize host.\n"); return 1; }
    if (tr_host_start(host) != 0) {
        fprintf(stderr, "Failed to listen on configured address and port.\n");
        tr_host_destroy(host); return 1;
    }
    printf("TailRemote host listening on %s (trusted network only)\n", tr_host_url(host));
    puts("Press Ctrl-C to stop.");
    fflush(stdout);
    struct timespec delay = {.tv_nsec = 200000000L};
    while (!stop_requested) nanosleep(&delay, NULL);
    tr_host_destroy(host);
    return 0;
}
