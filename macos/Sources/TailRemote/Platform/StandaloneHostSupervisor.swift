#if TAILREMOTE_HOST_ONLY
import Foundation
import Darwin
import SystemConfiguration

/// The optional sudo entry point keeps the network/video Host unprivileged.
/// The parent serves only the existing local, authenticated input protocol.
@MainActor
// The App shell can launch the ordinary Host and use its own approved helper instead.
enum StandaloneHostSupervisor {
    static func run(_ options: [String]) -> Never {
        guard options.first != "permissions" else {
            fputs("tinyremoted: run permissions as the logged-in user, without sudo.\n", stderr)
            exit(2)
        }
        var consoleUID: uid_t = 0
        guard let rawUID = ProcessInfo.processInfo.environment["SUDO_UID"],
              let uid = uid_t(rawUID), uid != 0,
              let user = SCDynamicStoreCopyConsoleUser(nil, &consoleUID, nil) as String?,
              user != "loginwindow", uid == consoleUID,
              let binary = Bundle.main.executablePath else {
            fputs("tinyremoted: start with sudo from the active desktop user's session.\n", stderr)
            exit(1)
        }
        let child = Process()
        child.executableURL = URL(fileURLWithPath: "/usr/bin/sudo")
        // sudo performs the real UID/GID and supplementary-group transition;
        // -n guarantees there is no second elevation prompt. No shell is used.
        var args = ["-n", "-H", "-u", "#\(uid)"]
        if ProcessInfo.processInfo.environment["TAILREMOTE_TOKEN"] != nil {
            args.append("--preserve-env=TAILREMOTE_TOKEN")
        }
        child.arguments = args + ["--", binary, "serve"] + options
        child.standardInput = FileHandle.standardInput
        child.standardOutput = FileHandle.standardOutput
        child.standardError = FileHandle.standardError
        print("TinyRemote: input supervisor running; Host will run as \(user) (uid \(uid))")
        fflush(stdout)
        PrivilegedInputDaemon.run(hostProcess: child)
    }
}
#endif
