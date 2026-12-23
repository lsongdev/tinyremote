#pragma once
#ifdef TAILREMOTE_HOST_ONLY
#include "StandalonePolicy.h"
#else
#include "DirectNetwork.h"
#include "Tailnet.h"
#include "updater/Updater.h"
#endif
#include "Json.h"
#include "rtc/Session.h"
#include "transfer/Transfer.h"
#include "TailHTTP.h"
#include "SmallContainers.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace tv::host_detail {
using Req = http::Request;
using Res = http::Response;
struct Active { std::string owner, hostIP, clientId; bool direct = false; std::shared_ptr<Session> session; };
using SessionMap = tv::FlatMap<std::string, Active>;
#ifndef TAILREMOTE_HOST_ONLY
struct AuthFailures {
    tv::FlatMap<std::string, std::vector<std::chrono::steady_clock::time_point>> byPeer;
    void clear() {
        byPeer.clear();
    }
};
#endif
struct HostState {
    bool test = false;
    bool physicalModes = false;
    int port = 0;
    std::string localHost;
#ifdef TAILREMOTE_HOST_ONLY
    std::string bindAddress;
    std::string startupToken;
    standalone::Sessions authSessions;
    standalone::RateLimit authRate;
#else
    std::string localKey;
#endif
    std::wstring web;
    std::mutex mutex;
    std::mutex displayModeMutex;
#ifndef TAILREMOTE_HOST_ONLY
    Tailnet net;
    DirectConfig directCfg;
    std::string directError;
#endif
    std::string lastSessionError;
    std::string lastSessionErrorCode;
    uint64_t lastSessionErrorAtMs = 0;
#ifndef TAILREMOTE_HOST_ONLY
    std::string lastVddInstallError;
    AuthFailures authFailures;
#endif
    Rtc rtc;
    Transfer transfer;
#ifndef TAILREMOTE_HOST_ONLY
    updater::RemoteManager updaterMgr;
#endif
    SessionMap sessions;
    bool restorePending = false;
    std::optional<std::chrono::steady_clock::time_point> idleSince;
    std::function<bool(const Req&)> local;
#ifndef TAILREMOTE_HOST_ONLY
    std::function<bool(int, int)> tailscaleProxyVerifier;
#endif
    std::function<std::vector<Display>()> available;

    explicit HostState(std::wstring transferDir = {}) : transfer(std::move(transferDir)) {}
};
#ifndef TAILREMOTE_HOST_ONLY
struct ProgressiveDiscovery {
    std::mutex mu;
    std::condition_variable cv;
    bool running = false;
    bool finished = false;
    std::vector<TailnetPeer> partial;
    std::thread worker;
};
struct PeerNetworkInfo {
    std::string peerId;
    std::string networkPath;
};
inline PeerNetworkInfo lookupPeerNetworkInfo(const std::vector<TailnetPeer>& peers, std::string_view owner) {
    PeerNetworkInfo out;
    for (const auto& peer : peers) {
        for (const auto& ip : peer.ips) {
            if (ip == owner) {
                out.peerId = peer.id;
                if (!peer.curAddr.empty()) out.networkPath = "direct";
                else if (!peer.relay.empty()) out.networkPath = "relay:" + peer.relay;
                return out;
            }
        }
    }
    return out;
}
#endif
inline void recordSessionDiagLocked(HostState& state, const SessionDiag& d) {
    if (!d.error.empty()) {
        state.lastSessionError = d.error;
        state.lastSessionErrorCode = d.errorCode;
        state.lastSessionErrorAtMs = GetTickCount64();
    } else if (d.connectedAtMs > state.lastSessionErrorAtMs) {
        state.lastSessionError.clear();
        state.lastSessionErrorCode.clear();
    }
}
void reply(Res& res, const MutJsonDoc& body, int status = 200);
void replyEmpty(Res& res, int status = 200);
void replyError(Res& res, std::string_view msg, int status = 400);
#ifndef TAILREMOTE_HOST_ONLY
void writeUpdateStatus(MutJsonVal out, const updater::RemoteSnapshot& s);
#endif
JsonDoc parseBody(const std::string& text);
std::string peerIP(const Req& req);
std::string directPeerIP(const Req& req);
#ifdef TAILREMOTE_HOST_ONLY
bool standaloneCookieValidLocked(const Req& req, const HostState& state);
#else
bool isDirectCookieValid(const Req& req, const std::string& token);
void registerTailnetAuth(http::Server& server, HostState& state);
void registerDirectAuth(http::Server& srv, HostState& state);
void expireAuthFailures(HostState& state);
#endif
void registerSessionRoutes(http::Server& srv, bool isDirect, HostState& state);
#ifndef TAILREMOTE_HOST_ONLY
void registerCommonRoutes(http::Server& srv, bool isDirect, HostState& state);
void registerPeersRoute(http::Server& server, HostState& state, ProgressiveDiscovery& progDisc,
                        std::atomic<bool>& quitting, std::function<void()> onLocalRequest = {});
#endif
} // namespace tv::host_detail
