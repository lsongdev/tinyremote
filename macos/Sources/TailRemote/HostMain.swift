import Foundation

@main
@MainActor
enum HostMain {
    static func main() {
        var args = Array(CommandLine.arguments.dropFirst())
        if args.first == "serve" { args.removeFirst() }
        StandaloneHost.run(args)
    }
}
