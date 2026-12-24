import Foundation
import Darwin

@main
@MainActor
enum HostMain {
    static func main() {
        var args = Array(CommandLine.arguments.dropFirst())
        if args.first == "input" { PrivilegedInputDaemon.runStandalone(Array(args.dropFirst())) }
        if args.first == "serve" { args.removeFirst() }
        if geteuid() == 0 && args != ["--help"] && args != ["-h"] {
            StandaloneHostSupervisor.run(args)
        }
        StandaloneHost.run(args)
    }
}
