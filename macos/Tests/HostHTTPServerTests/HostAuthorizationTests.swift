import Foundation
import XCTest
@testable import TailRemote

final class HostAuthorizationTests: XCTestCase {
    func testTokenPolicyAndOpaqueExpiringSession() async throws {
        let token = String(repeating: "t", count: 64)
        let policy = TokenAuthorizationPolicy(token: token)
        let accepted = await policy.allows(token: token, peerIP: "127.0.0.1")
        let rejected = await policy.allows(token: token + "x", peerIP: "127.0.0.1")
        XCTAssertTrue(accepted)
        XCTAssertFalse(rejected)
        var authorization = HostAuthorization(policy: policy)
        let now = Date(timeIntervalSince1970: 100)
        let session = try XCTUnwrap(authorization.issueSession(now: now))
        XCTAssertNotEqual(session, token)
        XCTAssertFalse(authorization.hasSession(token, now: now))
        XCTAssertTrue(authorization.hasSession(session, now: now))
        XCTAssertFalse(authorization.hasSession(session, now: now.addingTimeInterval(24 * 60 * 60)))
        let restarted = HostAuthorization(policy: policy)
        XCTAssertNotEqual(restarted.generation, authorization.generation)
        XCTAssertFalse(restarted.hasSession(session, now: now))
    }
}
