# Windows host

Install via the single-file `TailRemote-windows-x64-setup.exe` installer (or extract the portable `.zip` and run `TailRemote.exe` in the signed-in desktop session). Install Tailscale, connect it to the tailnet and enable HTTPS (or switch to LAN / VPN mode). The native Win32 panel uses the Windows system libraries. The tray menu opens the panel or quits the host. Use the HTTPS address shown in the panel on another tailnet device.

## Command-line build

Use PowerShell, CMake 3.24+, Visual Studio 2022 C++ Build Tools with the target architecture and a recent Windows 10/11 SDK. The IDE is optional. The build script verifies downloaded SDKs and headers and writes intermediate files under LocalAppData/TailRemoteBuild.

```powershell
.\windows\build.ps1 -Architecture x64
```

No MSYS2, MinGW, or FFmpeg toolchain is required - hardware encoding uses native Windows Media Foundation directly with zero third-party DLLs, and media transport uses the in-tree C TailRTC core.

The host advertises hardware H.265 (HEVC Main Level 5.2) alongside H.264 when a low-latency hardware HEVC encoder is verified at startup, and selects the requested or preferred codec at session startup. It samples encoders available on the capture adapter, tests other adapters when the local choices miss the frame deadline, and falls back to H.264 (with software Media Foundation as last resort) when hardware HEVC is unavailable. The browser can receive WASAPI loopback audio via TailOpus (in-tree RFC 6716 CELT encoder). Encoder availability depends on the GPU driver and installed media components. Windows N editions require the appropriate media components. Desktop Duplication provides the main capture path. The optional monitor/window capture fallback uses Windows Graphics Capture interop available from Windows 10 version 1903. In Display, choose a supported physical resolution or match the viewer's pixel dimensions. Windows keeps the current DPI scaling. Restore returns to the original mode, and closing the last viewer restores temporary changes after a three-second grace period. Virtual displays are supported via 1-click guided installation of the open-source Windows Virtual Display Driver (with Cloudflare R2 mirror and SHA-256 verification).

## Tests

Pass `-UnitTests` (or `-Tests`) when building to compile the Windows CTest unit test suite, then run `ctest` from the build directory:

```powershell
.\windows\build.ps1 -Architecture x64 -UnitTests
ctest --test-dir "$env:LOCALAPPDATA\TailRemoteBuild\build-x64" -C Release --output-on-failure
```

Pass `-HttpTests` to build `tailremote-http-test.exe` for the raw TCP HTTP contract suite in `tests/windows/test_http_contract.py`.

To run the native Win32 panel UI smoke test in an interactive Windows session, run `tests/gui/windows_ui_smoke.ps1`.

## Standalone foreground host

From repository root on Windows with Visual Studio C++ tools, Windows SDK, CMake
and Python 3 installed, build the independent console executable:

```powershell
./windows/build.ps1 -HostOnly -UnitTests
```

The output is `build/tinyremoted-windows-amd64.exe`, with Web resources embedded
as native PE resources. It does not require an adjacent Web directory or the
legacy tray app, and does not install a service, firewall rule, or virtual
display driver. The old desktop build is unchanged.

```powershell
./build/tinyremoted-windows-amd64.exe --token-file C:\path\to\token.txt
./build/tinyremoted-windows-amd64.exe --listen 192.168.1.10 --port 7444 --token-file C:\path\to\token.txt
```

Default listener: `127.0.0.1:7444`. Use only loopback or an explicit private
IPv4 address (including VPN addresses). Provide a random token of
8–256 printable ASCII characters (including punctuation, excluding spaces) via `--token-file` (preferred), `--token`, or
`TAILREMOTE_TOKEN`. Signaling is HTTP, so use it locally or via a trusted
encrypted VPN, never on the public Internet. Ctrl+C stops the foreground host.
The browser submits the token to the authentication endpoint; the returned
opaque cookie expires after 24 hours, and restart invalidates all sessions.
There is no URL-token shortcut.

The native host uses the existing interactive-session Windows capture,
hardware/software encoding, keyboard/mouse, and file/clipboard routes.
Privileged remote unlock/SAS, virtual display setup, Tailscale orchestration,
peer discovery, system tray, and automated updates are not included. Use
`--web-root DIR` to override the embedded assets for development.
