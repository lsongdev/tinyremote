// swift-tools-version: 5.10
import Foundation
import PackageDescription

let hostOnly = ProcessInfo.processInfo.environment["TAILREMOTE_HOST_ONLY"] == "1"
let embedWeb = hostOnly && ProcessInfo.processInfo.environment["TAILREMOTE_EMBED_WEB"] == "1"
let skipWebRTC = hostOnly || ProcessInfo.processInfo.environment["TAILREMOTE_SKIP_WEBRTC"] == "1"
let localWebRTCPath = ProcessInfo.processInfo.environment["TAILREMOTE_WEBRTC_LOCAL_PATH"]

var packageDeps: [Package.Dependency] = []
var packageTargets: [Target] = []
let webrtcDep: Target.Dependency?

func resolveBinaryTargetPath(_ rawPath: String) -> String {
    guard rawPath.hasPrefix("/") else { return rawPath }
    let baseComponents = URL(fileURLWithPath: #filePath).deletingLastPathComponent().standardizedFileURL.pathComponents
    let targetComponents = URL(fileURLWithPath: rawPath).standardizedFileURL.pathComponents
    var common = 0
    while common < baseComponents.count && common < targetComponents.count && baseComponents[common] == targetComponents[common] {
        common += 1
    }
    let up = Array(repeating: "..", count: baseComponents.count - common)
    let down = targetComponents[common...]
    return (up + down).joined(separator: "/")
}

if skipWebRTC {
    webrtcDep = nil
} else if let localWebRTCPath, !localWebRTCPath.isEmpty {
    packageTargets.append(.binaryTarget(name: "WebRTC", path: resolveBinaryTargetPath(localWebRTCPath)))
    webrtcDep = "WebRTC"
} else {
    packageDeps.insert(.package(url: "https://github.com/stasel/WebRTC.git", exact: "158.0.0"), at: 0)
    webrtcDep = .product(name: "WebRTC", package: "WebRTC")
}

let tailrtcRoot = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent()
    .deletingLastPathComponent()
    .appendingPathComponent("tailrtc")
    .standardizedFileURL
    .path

func isMbedTLS3Prefix(_ prefix: String) -> Bool {
    let fm = FileManager.default
    let buildInfoPath = "\(prefix)/include/mbedtls/build_info.h"
    let libPath = "\(prefix)/lib/libmbedtls.a"
    guard fm.fileExists(atPath: libPath),
          let contents = try? String(contentsOfFile: buildInfoPath, encoding: .utf8) else {
        return false
    }
    return contents.range(of: #"#define\s+MBEDTLS_VERSION_MAJOR\s+3\b"#, options: .regularExpression) != nil
}

var mbedtlsCandidates: [String] = []
if let envMbedtlsPrefix = ProcessInfo.processInfo.environment["TAILRTC_MBEDTLS_PREFIX"],
   !envMbedtlsPrefix.isEmpty {
    mbedtlsCandidates.append(envMbedtlsPrefix)
}
mbedtlsCandidates.append(contentsOf: [
    "\(tailrtcRoot)/.deps/mbedtls-min",
    "/opt/homebrew/opt/mbedtls@3",
    "/usr/local/opt/mbedtls@3",
    "/opt/homebrew/opt/mbedtls",
    "/usr/local/opt/mbedtls"
])
let mbedtlsPrefix = mbedtlsCandidates.first(where: isMbedTLS3Prefix)
    ?? mbedtlsCandidates.first(where: { FileManager.default.fileExists(atPath: "\($0)/lib/libmbedtls.a") })
    ?? "/opt/homebrew/opt/mbedtls@3"

let dtlsServerOnly = ProcessInfo.processInfo.environment["TAILRTC_DTLS_SERVER_ONLY"] == "1"
    && FileManager.default.fileExists(atPath: "\(mbedtlsPrefix)/lib/libmbedtls_srv.a")

var cTailRTCCFlags = [
    "-Wno-shorten-64-to-32",
    "-I\(tailrtcRoot)/include",
    "-I\(tailrtcRoot)/src",
    "-I\(mbedtlsPrefix)/include"
]
if dtlsServerOnly {
    cTailRTCCFlags.append("-DTAILRTC_DTLS_SERVER_ONLY=1")
}
let mbedtlsSSLLib = dtlsServerOnly
    ? "\(mbedtlsPrefix)/lib/libmbedtls_srv.a"
    : "\(mbedtlsPrefix)/lib/libmbedtls.a"

packageTargets.append(contentsOf: [
    .target(
        name: "CTailRTC",
        cSettings: [
            .unsafeFlags(cTailRTCCFlags)
        ],
        linkerSettings: [
            .unsafeFlags([
                mbedtlsSSLLib,
                "\(mbedtlsPrefix)/lib/libmbedx509.a",
                "\(mbedtlsPrefix)/lib/libmbedcrypto.a"
            ]),
            .linkedFramework("Security"),
            .linkedFramework("CoreFoundation")
        ]
    ),
    .target(name: "VirtualDisplay", linkerSettings: [.linkedFramework("CoreGraphics"), .linkedFramework("Foundation")]),
    // Executable targets are selected below; SwiftPM disallows overlapping source paths.
])

if hostOnly {
    packageTargets.append(.executableTarget(
        name: "TailRemoteHost", dependencies: ["CTailRTC", "VirtualDisplay"],
        path: "Sources/TailRemote",
        exclude: ["App.swift", "CLI.swift", "UI", "AITroubleshoot.swift", "NonModalAlert.swift",
                  "Updater.swift", "UpdaterInstall.swift", "UpdaterTypes.swift", "TSAccess.swift",
                  "TailscaleProxyPeer.swift", "PeerDiscovery.swift", "WakeOnLAN.swift", "DirectNetworkBonjour.swift",
                  "Platform/NativeFileDrag.swift", "Platform/PrivilegedInputDaemon.swift"],
        swiftSettings: [.define("TAILREMOTE_HOST_ONLY")] + (embedWeb ? [.define("TAILREMOTE_EMBED_WEB")] : [])
    ))
} else {
    packageTargets.append(contentsOf: [
        .executableTarget(name: "TailRemote", dependencies: ["CTailRTC", "VirtualDisplay"], exclude: ["HostMain.swift"]),
        .testTarget(name: "HostHTTPServerTests", dependencies: ["TailRemote"])
    ])
}

if let webrtcDep {
    packageTargets.append(contentsOf: [
        .target(name: "RTCAudioDeviceSupport", dependencies: [webrtcDep]),
        .testTarget(name: "MediaTransportTests", dependencies: ["TailRemote", "RTCAudioDeviceSupport", webrtcDep])
    ])
}

let package = Package(
    name: "TailRemote",
    platforms: [.macOS(.v13)],
    products: hostOnly ? [.executable(name: "tailremote-host", targets: ["TailRemoteHost"])] : [.executable(name: "TailRemote", targets: ["TailRemote"])],
    dependencies: packageDeps,
    targets: packageTargets
)
