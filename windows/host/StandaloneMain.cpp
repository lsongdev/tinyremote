#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <roapi.h>
#include <objbase.h>
#include "HostInternal.h"
#include "I18n.h"
#include "WinFs.h"
#include "media/DesktopSync.h"
#include <cstdio>
#include <utility>

namespace tv::host_detail {
void reply(Res& res, const MutJsonDoc& body, int status) {
    res.status = status;
    res.set_content(body.dump(), "application/json");
}
void replyEmpty(Res& res, int status) {
    res.status = status;
    res.set_content("{}", "application/json");
}
void replyError(Res& res, std::string_view msg, int status) {
    auto doc = MutJsonDoc::object();
    doc.root().set("error", msg);
    reply(res, doc, status);
}
JsonDoc parseBody(const std::string& text) { return JsonDoc::parse(text); }
std::string directPeerIP(const Req& req) {
    return req.remote_addr.empty() ? "unknown" : req.remote_addr;
}
std::string peerIP(const Req& req) { return directPeerIP(req); } // no proxy header trust

namespace {
std::string_view trim(std::string_view value) {
    const auto a = value.find_first_not_of(" \t\r\n");
    if (a == value.npos) return {};
    return value.substr(a, value.find_last_not_of(" \t\r\n") - a + 1);
}
std::string extractCookie(const Req& req) {
    const auto header = req.get_header_value("Cookie");
    std::string_view remaining(header);
    std::string found;
    while (!remaining.empty()) {
        auto semi = remaining.find(';');
        auto part = trim(remaining.substr(0, semi));
        if (part.starts_with("tr_auth=")) {
            if (!found.empty()) return {}; // reject ambiguous duplicate credentials
            found.assign(part.substr(8));
            if (!standalone::validSessionKey(found)) return {};
        }
        if (semi == remaining.npos) break;
        remaining.remove_prefix(semi + 1);
    }
    return found;
}
std::string randomSessionKey() {
    std::array<unsigned char, 32> bytes{};
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return {};
    std::string out;
    out.reserve(64);
    static constexpr char hex[] = "0123456789abcdef";
    for (auto byte : bytes) {
        out.push_back(hex[byte >> 4]);
        out.push_back(hex[byte & 15]);
    }
    SecureZeroMemory(bytes.data(), bytes.size());
    return out;
}
void authError(Res& res, std::string_view msg, int status, int retry = 0) {
    if (retry > 0) res.set_header("Retry-After", std::to_string(retry));
    auto doc = MutJsonDoc::object();
    doc.root().set("error", msg).set("authRequired", true);
    reply(res, doc, status);
}
std::string mimeForPath(std::string_view path) {
    if (path.ends_with(".html")) return "text/html; charset=utf-8";
    if (path.ends_with(".js")) return "application/javascript; charset=utf-8";
    if (path.ends_with(".css")) return "text/css; charset=utf-8";
    if (path.ends_with(".json")) return "application/json; charset=utf-8";
    if (path.ends_with(".webmanifest")) return "application/manifest+json; charset=utf-8";
    if (path.ends_with(".png")) return "image/png";
    if (path.ends_with(".svg")) return "image/svg+xml";
    if (path.ends_with(".webp")) return "image/webp";
    if (path.ends_with(".woff2")) return "font/woff2";
    return "application/octet-stream";
}
#ifdef TAILREMOTE_EMBED_WEB
struct Asset { std::string_view path; unsigned id; };
constexpr Asset assets[] = {
#include "standalone_web.generated.inc"
};
bool embeddedAsset(std::string_view path, std::string& body) {
    for (const auto& asset : assets) {
        if (asset.path != path) continue;
        HMODULE module = GetModuleHandleW(nullptr);
        auto resource = FindResourceW(module, MAKEINTRESOURCEW(asset.id), RT_RCDATA);
        if (!resource) return false;
        DWORD size = SizeofResource(module, resource);
        auto memory = LoadResource(module, resource);
        auto* bytes = memory ? static_cast<const char*>(LockResource(memory)) : nullptr;
        if (!bytes && size) return false;
        body.assign(bytes ? bytes : "", size);
        return true;
    }
    return false;
}
#else
bool embeddedAsset(std::string_view, std::string&) { return false; }
#endif
bool readSmallFile(const std::wstring& path, std::string& out) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= 512 * 1024;
    if (ok) {
        out.resize(static_cast<size_t>(size.QuadPart));
        DWORD got = 0;
        ok = ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) &&
             got == out.size();
    }
    CloseHandle(file);
    return ok;
}
std::string escapeInlineJson(std::string_view json) {
    std::string out;
    for (size_t i = 0; i < json.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(json[i]);
        if (c == '<') out += "\\u003c";
        else if (c == '>') out += "\\u003e";
        else if (c == '&') out += "\\u0026";
        else if (c == 0xe2 && i + 2 < json.size() &&
                 static_cast<unsigned char>(json[i+1]) == 0x80 &&
                 (static_cast<unsigned char>(json[i+2]) == 0xa8 ||
                  static_cast<unsigned char>(json[i+2]) == 0xa9)) {
            out += static_cast<unsigned char>(json[i+2]) == 0xa8 ? "\\u2028" : "\\u2029";
            i += 2;
        } else out.push_back(static_cast<char>(c));
    }
    return out;
}
std::string hostname() {
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD len = ARRAYSIZE(name);
    return GetComputerNameW(name, &len) ? i18n::toUtf8(std::wstring_view(name, len)) : "windows-host";
}
MutJsonDoc statusDoc(HostState& state) {
    auto doc = MutJsonDoc::object();
    auto payload = doc.root();
    auto outputs = state.available();
    SYSTEM_POWER_STATUS power{};
    bool laptop = GetSystemPowerStatus(&power) && power.BatteryFlag != 128 && power.BatteryFlag != 255;
    bool locked = isCurrentProcessSessionLocked();
    payload.set("name", hostname()).set("platform", "windows")
           .set("deviceType", laptop ? "laptop" : "desktop")
           .set("language", "en").set("url", "http://" + state.localHost)
           .set("screenRecording", !outputs.empty() && !locked)
           .set("accessibility", !outputs.empty() && !locked)
           .set("sameDevice", false).set("localSettings", false)
           .set("launchAtLogin", false).set("remoteUnlock", false)
           .set("displayModes", false).set("virtualDisplays", false)
           .set("virtualDisplayDriverInstalled", false);
    auto codecs = payload.addArr("codecs");
    if (state.rtc.hevcSupported()) codecs.push("H265");
    codecs.push("H264");
    auto screens = payload.addArr("displays");
    for (const auto& d : outputs) {
        auto row = screens.pushObj();
        int w = d.bounds.right - d.bounds.left, h = d.bounds.bottom - d.bounds.top;
        int dpi = d.dpi ? static_cast<int>(d.dpi) : 96;
        row.set("id", d.id).set("name", d.id)
           .set("width", MulDiv(w, 96, dpi)).set("height", MulDiv(h, 96, dpi))
           .set("pixelWidth", w).set("pixelHeight", h).set("refreshRate", d.refreshRate)
           .set("primary", d.primary).set("isVirtual", false).set("gpu", d.gpu).set("hdr", d.hdr);
    }
    std::lock_guard lock(state.mutex);
    payload.set("connections", static_cast<uint64_t>(state.sessions.size()));
    auto sessions = payload.addArr("sessions");
    for (const auto& [sid, active] : state.sessions) {
        auto d = active.session->diagnostics();
        recordSessionDiagLocked(state, d);
        auto item = sessions.pushObj();
        item.set("id", sid).set("direct", true).set("connectionState", d.connectionState)
            .set("iceState", d.iceState).set("width", d.width).set("height", d.height)
            .set("fps", d.fps).set("framesEncoded", d.framesEncoded);
        if (!d.encoder.empty()) item.set("encoder", d.encoder);
        if (!d.capture.empty()) item.set("capture", d.capture);
    }
    if (!state.lastSessionError.empty()) payload.set("lastSessionError", state.lastSessionError);
    if (!state.lastSessionErrorCode.empty()) payload.set("lastSessionErrorCode", state.lastSessionErrorCode);
    return doc;
}
bool bodyAllowed(const Req& req, Res& res) {
    if (req.method == "GET" || req.method == "HEAD" || req.path == "/api/files/upload") return true;
    if (req.has_header("Transfer-Encoding")) {
        replyError(res, "Chunked transfer encoding is not supported on this endpoint", 411);
        return false;
    }
    size_t limit = req.path == "/api/auth" ? 2048 :
        req.path == "/api/clipboard" ? 4 * 1024 * 1024 : 512 * 1024;
    if (req.contentLength > limit) {
        replyError(res, "Request body too large", 413);
        return false;
    }
    return true;
}
} // namespace

bool standaloneCookieValidLocked(const Req& req, const HostState& state) {
    return state.authSessions.valid(extractCookie(req), GetTickCount64());
}

static void registerStandaloneRoutes(http::Server& server, HostState& state) {
    using Response = http::Server::HandlerResponse;
    server.set_pre_routing_handler([&](const Req& req, Res& res) {
        const bool readOnly = req.method == "GET" || req.method == "HEAD";
        const auto expectedOrigin = "http://" + state.localHost;
        const auto actualOrigin = req.get_header_value("Origin");
        if (req.get_header_value("Host") != state.localHost || req.has_header("Tailscale-Funnel-Request")) {
            replyError(res, "Unknown host.", 403);
            return Response::Handled;
        }
        if ((!readOnly && actualOrigin.empty()) ||
            (req.has_header("Origin") && actualOrigin != expectedOrigin)) {
            replyError(res, "Open this action from TailRemote.", 403);
            return Response::Handled;
        }
        const bool api = req.path.starts_with("/api/");
        if (req.path.starts_with("/t/") || req.path.starts_with("/T/") ||
            (!api && req.has_param("token"))) {
            replyError(res, "URL authentication is not supported.", 403);
            return Response::Handled;
        }
        if (req.path == "/api/auth" && req.method == "POST")
            return bodyAllowed(req, res) ? Response::Unhandled : Response::Handled;

        if (api) {
            {
                std::lock_guard lock(state.mutex);
                if (!standaloneCookieValidLocked(req, state)) {
                    res.set_header("Set-Cookie", "tr_auth=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0");
                    authError(res, "Authentication required.", 401);
                    return Response::Handled;
                }
            }
            if (req.path == "/api/device" || req.path == "/api/peers" ||
                req.path == "/api/wake" || req.path == "/api/direct" ||
                req.path == "/api/settings" || req.path.starts_with("/api/update/")) {
                replyError(res, "Not available in standalone mode.", 403);
                return Response::Handled;
            }
            return bodyAllowed(req, res) ? Response::Unhandled : Response::Handled;
        }
        if (!readOnly) {
            replyError(res, "Method not allowed", 405);
            return Response::Handled;
        }
        if (req.path == "/" || req.path == "/index.html" || req.path.starts_with("/display/"))
            return Response::Unhandled;
        if (req.path.find("..") != std::string::npos || req.path.find('\\') != std::string::npos) {
            replyError(res, "Forbidden", 403);
            return Response::Handled;
        }
        if (!state.web.empty()) return Response::Unhandled; // canonical disk mount
        std::string body;
        if (!embeddedAsset(req.path, body)) { res.status = 404; return Response::Handled; }
        res.set_header("Cache-Control", "no-cache");
        res.set_content(std::move(body), mimeForPath(req.path));
        return Response::Handled;
    });
    server.Post("/api/auth", [&](const Req& req, Res& res) {
        const auto peer = directPeerIP(req);
        const auto now = GetTickCount64();
        auto doc = JsonDoc::parse(req.body);
        auto token = doc.root().str("token");
        std::lock_guard lock(state.mutex);
        int retry = state.authRate.retryAfter(peer, now);
        if (retry) return authError(res, "Too many failed attempts. Try again in a minute.", 429, retry);
        const bool valid = standalone::validToken(token) && standalone::constantTimeEqual(token, state.startupToken);
        if (!token.empty()) SecureZeroMemory(token.data(), token.size());
        if (!valid) {
            state.authRate.failure(peer, now);
            return authError(res, "Invalid access token.", 401);
        }
        auto key = randomSessionKey();
        if (!state.authSessions.issue(key, now)) return replyError(res, "Could not create session.", 500);
        state.authRate.clear(peer);
        res.set_header("Referrer-Policy", "no-referrer");
        res.set_header("Set-Cookie", "tr_auth=" + key + "; HttpOnly; SameSite=Strict; Path=/; Max-Age=86400");
        replyEmpty(res);
    });
    server.Get("/api/status", [&](const Req&, Res& res) { reply(res, statusDoc(state)); });
    registerSessionRoutes(server, true, state);
    auto index = [&](const Req& req, Res& res) {
        std::string html;
        bool loaded = state.web.empty() ? embeddedAsset("/index.html", html) :
            readSmallFile(fs::join(state.web, L"index.html"), html);
        if (!loaded) { res.status = 404; return; }
        bool auth = false;
        {
            std::lock_guard lock(state.mutex);
            auth = standaloneCookieValidLocked(req, state);
        }
        if (auth && req.method == "GET") {
            const auto pos = html.find("<script");
            if (pos != html.npos)
                html.insert(pos, "<script>window.__trInitialStatus=" + escapeInlineJson(statusDoc(state).dump()) + ";</script>");
        }
        res.set_header("Cache-Control", "no-store");
        res.set_header("Referrer-Policy", "no-referrer");
        res.set_header("Content-Security-Policy", "frame-ancestors 'none'");
        res.set_content(std::move(html), "text/html; charset=utf-8");
    };
    server.Get("/", index);
    server.Get("/index.html", index);
    server.Get("/display/{id}", index);
    if (!state.web.empty()) server.mount(state.web);
}

static bool serveStandalone(std::string bind, uint16_t port, std::wstring web,
                            std::string token, std::atomic_bool& quitting) {
    HostState state;
    state.bindAddress = std::move(bind);
    state.port = port;
    state.localHost = state.bindAddress + ":" + std::to_string(port);
    state.web = std::move(web);
    state.startupToken = std::move(token);
    state.local = [](const Req&) { return false; };
    state.available = [] { return displays(); };

    http::Server server;
    registerStandaloneRoutes(server, state);
    if (!server.wsaOk() || !server.bind_to_port(state.bindAddress.c_str(), port)) {
        std::fprintf(stderr, "Failed to listen on configured address and port.\n");
        SecureZeroMemory(state.startupToken.data(), state.startupToken.size());
        return false;
    }
    state.rtc.startHevcProbe();
    std::jthread maintenance([&](std::stop_token stop) {
        bool powerActive = false;
        unsigned ticks = 0;
        while (!stop.stop_requested() && !quitting.load()) {
            Sleep(200);
            std::vector<std::shared_ptr<Session>> expired, targets;
            {
                std::lock_guard lock(state.mutex);
                if (++ticks % 5 == 0) {
                    for (auto it = state.sessions.begin(); it != state.sessions.end();) {
                        recordSessionDiagLocked(state, it->second.session->diagnostics());
                        if (it->second.session->expired()) {
                            expired.push_back(std::move(it->second.session));
                            it = state.sessions.erase(it);
                        } else ++it;
                    }
                }
                if (!state.sessions.empty() && ticks % 2 == 0)
                    for (const auto& [_, active] : state.sessions) targets.push_back(active.session);
                const bool active = !state.sessions.empty();
                if (active != powerActive) {
                    powerActive = active;
                    if (active) state.transfer.syncSequence();
                    SetThreadExecutionState(active ? ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED : ES_CONTINUOUS);
                }
            }
            if (!targets.empty())
                if (auto event = state.transfer.pollClipboard())
                    for (const auto& target : targets) target->sendBinary(*event);
        }
        if (powerActive) SetThreadExecutionState(ES_CONTINUOUS);
        server.stop();
    });
    std::printf("TailRemote host listening on http://%s (trusted network only)\nPress Ctrl-C to stop.\n",
                state.localHost.c_str());
    std::fflush(stdout);
    server.listen_after_bind(); // waits for workers to exit
    quitting.store(true);
    server.stop();
    maintenance.request_stop();
    maintenance.join();
    state.sessions.clear();
    SecureZeroMemory(state.startupToken.data(), state.startupToken.size());
    return true;
}
} // namespace tv::host_detail

namespace {
std::atomic_bool quitting = false;
BOOL WINAPI consoleControl(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT || event == CTRL_CLOSE_EVENT) {
        quitting.store(true);
        return TRUE;
    }
    return FALSE;
}
std::string ascii(std::wstring_view value) {
    std::string out;
    for (wchar_t c : value) {
        if (c > 127 || c == 0) return {};
        out.push_back(static_cast<char>(c));
    }
    return out;
}
bool readToken(const std::wstring& path, std::string& token) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    char buffer[1024]{};
    LARGE_INTEGER size{};
    DWORD got = 0;
    const bool ok = GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart < sizeof(buffer) &&
      ReadFile(file, buffer, static_cast<DWORD>(size.QuadPart), &got, nullptr) &&
      got == size.QuadPart;
    CloseHandle(file);
    if (ok) {
        std::string_view text(buffer, got);
        auto start = text.find_first_not_of(" \t\r\n");
        if (start != text.npos)
            token.assign(text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1));
    }
    SecureZeroMemory(buffer, sizeof(buffer));
    return ok;
}
void help() {
    std::puts("Usage: tinyremoted [--listen IPv4] [--port PORT] [--web-root DIR]\n"
              "                   [--token-file FILE | --token TOKEN]\n"
              "Defaults to 127.0.0.1:7444. Set TAILREMOTE_TOKEN or --token-file\n"
              "(preferred) to a random token of 8-256 printable ASCII characters (no spaces).\n"
              "Only loopback or an explicit private IPv4 address is allowed.\n"
              "HTTP signaling requires a trusted encrypted network. Never expose\n"
              "this service to the public Internet. Stop with Ctrl-C.");
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    std::string bind = "127.0.0.1", token;
    uint16_t port = 7444;
    std::wstring web;
    bool explicitToken = false, explicitWeb = false;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view flag(argv[i]);
        if (flag == L"--help" || flag == L"-h") { help(); return 0; }
        if (i + 1 >= argc) { std::fprintf(stderr, "Missing option value. See --help.\n"); return 2; }
        const std::wstring value(argv[++i]);
        if (flag == L"--listen") bind = ascii(value);
        else if (flag == L"--port") {
            if (!tv::standalone::validPort(ascii(value), port)) { std::fprintf(stderr, "Invalid port.\n"); return 2; }
        } else if (flag == L"--web-root") { explicitWeb = true; web = value; }
        else if (flag == L"--token" || flag == L"--token-file") {
            if (explicitToken) { std::fprintf(stderr, "Choose one token source.\n"); return 2; }
            explicitToken = true;
            if (flag == L"--token-file") {
                if (!readToken(value, token)) { std::fprintf(stderr, "Unable to read token file.\n"); return 2; }
            } else token = ascii(value);
        } else { std::fprintf(stderr, "Unknown option. See --help.\n"); return 2; }
    }
    if (!explicitToken) {
        wchar_t value[257]{};
        DWORD len = GetEnvironmentVariableW(L"TAILREMOTE_TOKEN", value, ARRAYSIZE(value));
        if (len > 0 && len < ARRAYSIZE(value)) token = ascii(std::wstring_view(value, len));
        SecureZeroMemory(value, sizeof(value));
    }
    SetEnvironmentVariableW(L"TAILREMOTE_TOKEN", nullptr);
    if (!tv::standalone::validToken(token)) {
        std::fprintf(stderr, "A token of 8-256 printable ASCII characters (no spaces) is required.\n"); return 2;
    }
    if (!tv::standalone::privateIPv4(bind)) {
        std::fprintf(stderr, "Use loopback or an explicit private IPv4 address.\n"); return 2;
    }
#ifndef TAILREMOTE_EMBED_WEB
    if (!explicitWeb) { explicitWeb = true; web = L"Web"; }
#endif
    if (explicitWeb) {
        web = tv::fs::canonicalPath(web);
        auto index = tv::fs::canonicalPath(tv::fs::join(web, L"index.html"));
        if (web.empty() || !tv::fs::isPathWithinRoot(index, web) || !tv::fs::isRegularFile(index)) {
            std::fprintf(stderr, "Web assets missing; specify --web-root DIR.\n"); return 2;
        }
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!SetConsoleCtrlHandler(consoleControl, TRUE)) {
        std::fprintf(stderr, "Could not install console control handler.\n"); return 1;
    }
    const HRESULT ro = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(ro)) { std::fprintf(stderr, "Could not initialize Windows Runtime.\n"); return 1; }
    bool ok = tv::host_detail::serveStandalone(std::move(bind), port, std::move(web), std::move(token), quitting);
    RoUninitialize();
    SetConsoleCtrlHandler(consoleControl, FALSE);
    return ok ? 0 : 1;
}
