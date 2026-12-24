# Development, Packaging & Testing

This document covers building TailRemote from source, signing/notarizing macOS releases, and running end-to-end tests.

---

## Build from Source

### macOS
Requires Xcode Command Line Tools (Swift 5.10+) on Apple Silicon (macOS 13.0+):

```sh
./macos/install.sh
open ~/Applications/TailRemote.app
```

This builds `TailRemote.app`, installs it to `~/Applications/TailRemote.app`, and symlinks the CLI to `/opt/homebrew/bin/tailremote`.

Settings are persisted in `~/Library/Application Support/TailRemote/settings.json`.

### Windows
Requires CMake 3.24+ and Visual Studio 2022 Build Tools. See [windows/README.md](../windows/README.md) for full Windows setup and build instructions:

```powershell
.\windows\build.ps1 -Architecture x64
```

### Omarchy / Arch Linux
Requires CMake, Ninja, GCC, `wayland`, `wayland-protocols`, `libpipewire`, `wl-clipboard`, and `curl`:

```sh
./tailrtc/scripts/build_mbedtls_min.sh
cmake -S linux -B linux/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build linux/build
ctest --test-dir linux/build --output-on-failure
```

### Slim WebRTC Source Build (macOS Benchmark / Receiver Harness Only)
Production macOS, Windows, and Linux builds use the in-tree C `tailrtc/` engine. If you want to run the macOS head-to-head `MediaTransport` benchmark against libwebrtc M158 as a reference receiver:

```sh
# macOS: build slim WebRTC.xcframework for the reference receiver / benchmark harness
./scripts/webrtc/build-macos.sh
TAILREMOTE_WEBRTC_LOCAL_PATH=/path/to/WebRTC.xcframework swift test --package-path macos
```

---

## Packaging & Notarization (macOS Release)

To build a signed `.dmg` and `.zip` for distribution (requires a `Developer ID Application` certificate):

```sh
# One-time setup for Apple notarization credentials
xcrun notarytool store-credentials tailremote \
  --apple-id <your-apple-id> \
  --team-id <YOUR_TEAM_ID> \
  --password <app-specific-password>

# Build, sign with hardened runtime, notarize, and staple
NOTARY_PROFILE=tailremote ./macos/release.sh
```

Output artifacts are written to `macos/dist/`.

---

## End-to-End Tests

With a virtual display active on macOS, run the visual input fixture on the host:

```sh
swift tests/e2e/input-fixture.swift
```

On the viewer machine (Chrome + Node.js 22+):

```sh
HEADED=1 node tests/e2e/viewer.mjs "$HOST_URL/display/virtual" --fixture
```

### Standalone macOS host (foreground CLI)

Build the separate host product with `macos/build.sh --host` (after building Mbed TLS). This target excludes the local GUI, updater, peer discovery, Tailscale orchestration, privileged input daemon and AppKit drag session; normal clipboard and keyboard/mouse operations still use approved native APIs (including system AppKit clipboard APIs, but no application UI). No App Bundle is required. The distribution embeds compressed browser assets in the executable; no external web directory is required. The original desktop build remains available separately.

```sh
# Generate a random 12-character token once; store it securely (owner-only permissions).
umask 077
openssl rand -hex 6 > tailremote.token
make
build/tinyremoted-darwin-arm64 --token-file tailremote.token
```

The default listener is loopback, port 7444. For an already configured trusted encrypted VPN, explicitly select that machine's private IPv4 address with `--listen ADDRESS`. Open `http://ADDRESS:7444` in the browser and enter the configured token. Custom passcodes may be 8–256 printable ASCII characters (including punctuation, excluding spaces); use random characters rather than a common numeric sequence, and keep the service on trusted networks. Each peer is throttled after repeated failed login attempts. The host exchanges it for an opaque process-local session credential (24-hour maximum, invalidated on restart); the startup token is never used as a cookie. `HostAuthorizationPolicy` is the small boundary for future explicitly configured authorization providers; the only current provider checks the startup token. TCP carries the site and authenticated signaling; WebRTC still uses peer-to-peer UDP for media and control. Do not expose this HTTP service on untrusted networks. Use `--web-root web` only to override embedded assets during development. macOS Screen Recording and Accessibility permissions remain required. Interactive terminal startup requests missing system permissions locally; approve them in System Settings. For explicit permission setup run `build/tinyremoted-darwin-arm64 permissions`, or `permissions --check` to inspect without prompting. Noninteractive startup and `--no-permission-prompt` only check permissions. Restart after granting if required. This mode does not automatically install a privileged helper or a login item. Stop in the foreground with Ctrl-C.

The same macOS host binary also has an explicit `input` foreground mode for the optional, separately administrator-authorized local input helper. It has no HTTP listener, uses a separate Unix-domain socket from the legacy App, and retains the original helper's code-signature and active-console-user checks. The normal Host remains unprivileged. Both processes must run compatible signed copies of the same build. Without the helper, protected input is not forwarded. The helper neither registers a login item nor modifies system permissions. For one-command operation, prefix the usual Host command with `sudo`. The root parent runs only the input helper and starts the ordinary Host as the active console user, retaining the terminal session. When the Host exits the helper shuts down too. Without `sudo`, ordinary Host behavior is unchanged. Stop any separately launched input helper before using this mode.

A future App wrapper can instead use the platform service manager to register the signed `input` executable mode and independently start `serve` as the ordinary user, keeping both modes in compatible signed copies of the same build. The local input transport stays unchanged; no GUI, system service registration, or elevated network listener is required in the CLI core.

Loopback regression: `python3 tests/macos/standalone_host.py /path/to/TailRemote` (no screen capture or remote session is created).

### macOS background service (launchd)

The two service definitions live in [Packaging/launchd](../macos/Packaging/launchd/). Use the thin [service script](../macos/service.sh) from the logged-in desktop user's shell (not with sudo) to fill the Host arguments, install the signed binary and plists, and call launchctl. It manages an ordinary user LaunchAgent for the Host and a machine-wide root LaunchDaemon for the input helper. This follows Apple's [LaunchDaemon/LaunchAgent separation](https://developer.apple.com/library/archive/documentation/MacOSX/Conceptual/BPSystemStartup/Chapters/CreatingLaunchdJobs.html); the network listener never runs as root.

```sh
# Preview plists; no installation or launchd changes.
macos/service.sh plan --listen 192.168.2.111
# Install both jobs (default loopback, owner-only generated token).
macos/service.sh install
macos/service.sh start
macos/service.sh status
macos/service.sh stop
macos/service.sh uninstall
# Or reinstall using an existing token and an explicit private address.
macos/service.sh install --listen 192.168.2.111 --token-file /absolute/path/to/tailremote.token
macos/service.sh start
```

Stop a manually launched Host/input helper before starting jobs. Install copies the signed executable and writes plists; start registers the jobs for the current session. Installed jobs load at login (Host) and system startup (input); stop unloads them until explicitly started or the next login/reboot. Uninstall removes only TinyRemote's installed jobs and binaries; token files and logs are preserved. Tokens never appear in the plist; inspect the protected token file locally when needed.

Screen Recording and Accessibility remain explicit user-granted permissions; the service script does not alter privacy settings or prompt at background startup. Because installed executables have a different path from a development build, verify permissions for the installed copy before relying on a background Host. The input job is a system service, not a root network process. The user LaunchAgent does not start before the desktop user logs in, so this is not a FileVault or pre-login remote console solution. Actual lock-screen behavior of the launchd-launched CLI helper needs real-device validation; the foreground sudo supervisor remains available.
