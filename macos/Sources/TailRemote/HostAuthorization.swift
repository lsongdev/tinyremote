import Foundation

/// Authorization is independent of discovery, network topology and UI. A future
/// externally configured policy may implement this interface; the default checks
/// only the startup token. No external policy is invoked by default.
protocol HostAuthorizationPolicy: Sendable {
    func allows(token: String, peerIP: String) async -> Bool
}

struct TokenAuthorizationPolicy: HostAuthorizationPolicy {
    let token: String

    func allows(token candidate: String, peerIP: String) async -> Bool {
        DirectNetworkConfig.constantTimeEqual(candidate, token)
    }
}

/// Process-local sessions: the configured token never becomes a browser cookie.
/// The HTTP server actor owns this value; reconfiguration/restart revokes it.
struct HostAuthorization {
    let generation = UUID()
    let policy: any HostAuthorizationPolicy
    private var sessions: [String: Date] = [:]
    private let ttl: TimeInterval = 24 * 60 * 60
    private let maxSessions = 128

    init(policy: any HostAuthorizationPolicy) { self.policy = policy }

    mutating func issueSession(now: Date = Date()) -> String? {
        sessions = sessions.filter { $0.value > now }
        if sessions.count >= maxSessions,
           let oldest = sessions.min(by: { $0.value < $1.value })?.key {
            sessions.removeValue(forKey: oldest)
        }
        let key = LocalKeyStore.generateKey()
        guard !key.isEmpty, sessions[key] == nil else { return nil }
        sessions[key] = now.addingTimeInterval(ttl)
        return key
    }

    func hasSession(_ key: String, now: Date = Date()) -> Bool {
        guard LocalKeyStore.isValidKey(key), let expires = sessions[key] else { return false }
        return expires > now
    }
}
