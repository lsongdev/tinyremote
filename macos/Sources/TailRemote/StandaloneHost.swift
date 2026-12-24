import Darwin
import AppKit
import Foundation

/// Foreground direct host. No AppDelegate, login item, Tailscale orchestration,
/// peer advertisements or application updates are started by this entry point.
@MainActor
enum StandaloneHost {
    #if TAILREMOTE_HOST_ONLY
    private static let commandName = "tinyremoted"
    #else
    private static let commandName = "tailremote serve"
    #endif
    #if TAILREMOTE_HOST_ONLY
    private static let inputHelp = "\n       \(commandName) input [--help]\n       sudo \(commandName) [host options] (optional lock-screen input)"
    #else
    private static let inputHelp = ""
    #endif
    static let help = """
    Usage: \(commandName) [--listen IPv4] [--port PORT] [--web-root DIR]
                            [--token-file FILE | --token TOKEN]
                            [--no-permission-prompt]
           \(commandName) permissions [--check]\(inputHelp)

    Defaults to 127.0.0.1:7444. Set TAILREMOTE_TOKEN or use --token-file
    (preferred) with a random token of 8–256 printable ASCII characters (no spaces).
    Specify the private IPv4 address explicitly for remote access.
    This service uses HTTP for signaling and must only be used locally or
    over a trusted encrypted network such as your own VPN. Never expose it
    to the public Internet. Stop with Ctrl-C.
    Interactive startup requests missing macOS recording/control permissions.
    Use permissions to request them explicitly, or --check for status only.
    """

    struct Options {
        var listen = "127.0.0.1"
        var port: UInt16 = 7444
        var webRoot: URL?
        var token: String?
        var promptPermissions = true

        static func parse(_ args: [String], environment: [String: String] = ProcessInfo.processInfo.environment) throws -> Self {
            var result = Self()
            var explicitToken = false
            var i = 0
            while i < args.count {
                let flag = args[i]
                i += 1
                if flag == "--trusted-network" { continue } // compatibility with the first CLI prototype
                if flag == "--no-permission-prompt" { result.promptPermissions = false; continue }
                guard i < args.count else { throw PlatformError("Missing value for \(flag).", status: 400) }
                let value = args[i]
                i += 1
                switch flag {
                case "--listen": result.listen = value
                case "--port":
                    guard let port = UInt16(value), DirectNetworkConfig.isValidPort(port) else {
                        throw PlatformError("Invalid port.", status: 400)
                    }
                    result.port = port
                case "--web-root": result.webRoot = URL(fileURLWithPath: value, isDirectory: true)
                case "--token", "--token-file":
                    guard !explicitToken else { throw PlatformError("Choose one token source.", status: 400) }
                    explicitToken = true
                    result.token = flag == "--token" ? value : try String(contentsOfFile: value, encoding: .utf8).trimmingCharacters(in: .whitespacesAndNewlines)
                default: throw PlatformError("Unknown serve option: \(flag).", status: 400)
                }
            }
            if !explicitToken { result.token = environment["TAILREMOTE_TOKEN"] }
            guard let token = result.token, (8...256).contains(token.utf8.count),
                  token.utf8.allSatisfy({ (0x21...0x7E).contains($0) }) else {
                throw PlatformError("A token of 8–256 printable ASCII characters (no spaces) is required.", status: 400)
            }
            guard let ip = parseIPv4(result.listen), ip[0] == 127 || isPrivate(ip) else {
                throw PlatformError("Use loopback or an explicit private IPv4 address.", status: 400)
            }
            if result.webRoot == nil && !EmbeddedWebAssets.available {
                let bundled = Bundle.main.resourceURL?.appendingPathComponent("Web", isDirectory: true)
                let adjacent = URL(fileURLWithPath: CommandLine.arguments[0]).standardizedFileURL.deletingLastPathComponent().appendingPathComponent("web", isDirectory: true)
                result.webRoot = bundled.flatMap { FileManager.default.fileExists(atPath: $0.appendingPathComponent("index.html").path) ? $0 : nil } ?? adjacent
            }
            if let root = result.webRoot {
                guard FileManager.default.fileExists(atPath: root.appendingPathComponent("index.html").path) else {
                    throw PlatformError("Web assets missing; specify --web-root /path/to/web.", status: 400)
                }
            } else if !EmbeddedWebAssets.available {
                throw PlatformError("Web assets missing; specify --web-root /path/to/web.", status: 400)
            }
            return result
        }

        private static func parseIPv4(_ value: String) -> [UInt8]? {
            let fields = value.split(separator: ".", omittingEmptySubsequences: false)
            let numbers = fields.compactMap { UInt8($0) }
            guard fields.count == 4, numbers.count == 4, numbers.map(String.init).joined(separator: ".") == value else { return nil }
            return numbers
        }

        private static func isPrivate(_ ip: [UInt8]) -> Bool {
            ip[0] == 10 || (ip[0] == 172 && (16...31).contains(ip[1])) ||
            (ip[0] == 192 && ip[1] == 168) || (ip[0] == 100 && (64...127).contains(ip[1])) ||
            (ip[0] == 169 && ip[1] == 254)
        }
    }

    @discardableResult
    private static func reportPermissions(prompt: Bool) -> Bool {
        let state = PlatformPermissions.requestMissingForStandalone(prompt: prompt)
        let screen = state["screen"] == true
        let control = state["control"] == true
        let privacyPath = "System Settings > Privacy & Security"
        let controlPanel = ProcessInfo.processInfo.isOperatingSystemAtLeast(
            OperatingSystemVersion(majorVersion: 27, minorVersion: 3, patchVersion: 0)
        ) ? "System & App Protection Override" : "Accessibility"
        print("Screen capture: \(screen ? "Granted" : "Not granted (\(privacyPath) > Screen & System Audio Recording)")")
        print("Keyboard and mouse: \(control ? "Granted" : "Not granted (\(privacyPath) > \(controlPanel); review the system's input-control request)")")
        return screen && control
    }

    static func run(_ args: [String]) -> Never {
        if args == ["--help"] || args == ["-h"] { print(help); exit(0) }
        #if TAILREMOTE_HOST_ONLY
        guard geteuid() != 0 else {
            fputs("tinyremoted: network Host must run as a normal user.\n", stderr); exit(1)
        }
        #endif
        if args.first == "permissions" {
            guard args.count == 1 || args == ["permissions", "--check"] else {
                fputs("Usage: \(commandName) permissions [--check]\n", stderr)
                exit(2)
            }
            let checkOnly = args.count == 2
            let ready = reportPermissions(prompt: !checkOnly)
            exit(checkOnly && !ready ? 1 : 0)
        }
        let options: Options
        do { options = try Options.parse(args) }
        catch { fputs("\(commandName): \(error.localizedDescription)\n", stderr); exit(2) }
        let interactive = isatty(STDIN_FILENO) == 1 && isatty(STDERR_FILENO) == 1
        reportPermissions(prompt: interactive && options.promptPermissions)
        let config = DirectNetworkConfig(enabled: true, port: options.port, token: options.token!)
        let host = HostController(standaloneBindHost: options.listen, directConfig: config)
        let transfer = host.transfer
        let server = HostHTTPServer(
            webRoot: options.webRoot, directBindHost: options.listen,
            advertiseDirect: false, allowURLToken: false,
            handler: { request in await host.handle(request) },
            createUpload: { filename, destination, relativePath, transferId, isDirectory, destinationPath in
                try await HTTPFileIO.run {
                    try transfer.createUploadFileWithLease(filename: filename, destination: destination, relativePath: relativePath, transferId: transferId, isDirectory: isDirectory, destinationPath: destinationPath)
                }
            },
            downloadLookup: { token in
                await MainActor.run {
                    guard let entry = transfer.download(for: token) else { return nil }
                    return (entry.url, entry.name)
                }
            }
        )
        // Nothing listens until configureDirect succeeds. The other, Tailscale
        // loopback listener is never run. SIGINT/SIGTERM close active sessions.
        let signals = [SIGINT, SIGTERM].map { sig -> DispatchSourceSignal in
            signal(sig, SIG_IGN)
            let source = DispatchSource.makeSignalSource(signal: sig, queue: .main)
            source.setEventHandler {
                Task { @MainActor in
                    await server.stop()
                    host.media.endDirectViewers()
                    exit(0)
                }
            }
            source.resume()
            return source
        }
        Task { @MainActor in
            do {
                try await server.configureDirect(config)
                print("TailRemote host listening on http://\(options.listen):\(options.port) (trusted network only)")
                fflush(stdout)
            } catch {
                fputs("\(commandName): \(error.localizedDescription)\n", stderr)
                exit(1)
            }
        }
        // WindowServer publishes virtual display modes through the AppKit event loop.
        // Remain a background-only host without windows or a Dock item.
        let app = NSApplication.shared
        app.setActivationPolicy(.prohibited)
        withExtendedLifetime(signals) { app.run() }
        exit(0)
    }
}
