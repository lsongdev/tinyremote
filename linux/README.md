# Linux host

Native C11 Wayland and X11 host with PipeWire audio, Wayland/portal capture and input, hardware HEVC/H.264 encoding (NVENC, VA-API, and x264/OpenH264 software fallback), native Wayland Hub UI, clipboard sync (`wl-clipboard`), sleep inhibit, Wake-on-LAN, and in-app updates.

## Install

- **Arch Linux / Omarchy (x86_64):**
  ```sh
  sudo pacman -U tailremote-*.pkg.tar.zst
  systemctl --user enable --now tailremote-host.service
  ```
- **Ubuntu 24.04+ / Debian (amd64 / arm64):**
  ```sh
  sudo apt install ./tailremote*amd64.deb   # or tailremote*arm64.deb
  systemctl --user enable --now tailremote-host.service
  ```

Enable HTTPS Certificates in your [Tailscale Admin Console](https://login.tailscale.com/admin/dns) (or switch TailRemote to **LAN / VPN** mode), then run `tailremote status` or open the Hub UI (`tailremote`) to connect.

## Support Matrix

### Tested & Supported

These environments are actively tested on real x86_64 and ARM64 (`.deb`) setups and receive full bugfix support:

| Environment | Packaging | Capture & Input | Audio | Virtual Display | Hardware Video |
| :--- | :--- | :--- | :---: | :---: | :--- |
| **Hyprland** (Omarchy / Arch) | `.pkg.tar.zst` | Native Wayland / wlroots | **Yes** | **Yes** | NVENC / VA-API / SW |
| **Sway** (Arch / Ubuntu / Debian) | `.pkg.tar.zst` / `.deb` | Native Wayland / wlroots | **Yes** | **Yes** | NVENC / VA-API / SW |
| **GNOME Wayland** (Ubuntu 24.04+ / Arch) | `.deb` / `.pkg.tar.zst` | `xdg-desktop-portal` + PipeWire | **Yes** | **Yes**¹ | NVENC / VA-API / SW |
| **KDE Plasma 6 Wayland** (Arch / Ubuntu / Debian) | `.pkg.tar.zst` / `.deb` | `xdg-desktop-portal` + PipeWire | **Yes** | **Yes**² | NVENC / VA-API / SW |

<sub>¹ GNOME virtual displays use `xdg-desktop-portal` with live Match Screen resize; requires a one-time local approval (remembered automatically) and an active unlocked session.</sub><br />
<sub>² KDE virtual displays require Plasma 6.5+ (live Match Screen resize requires Plasma 6.8+) and a one-time local approval (remembered automatically).</sub><br />
<sub>System audio uses PipeWire across all supported sessions. Display wake (DPMS) works on Hyprland and Sway; sleep inhibit works on the listed Wayland sessions.</sub>

### Best-Effort

May work via standard Wayland protocols, without per-compositor guarantees:

- Other Wayland compositors implementing `xdg-desktop-portal` (`ScreenCast` + `RemoteDesktop`) + PipeWire, or standard `wlroots` screencopy / virtual-pointer / virtual-keyboard protocols (e.g. Niri, River, COSMIC).
- Other Linux distributions (e.g. Fedora, NixOS, openSUSE) built from source with CMake + Ninja.

### Native X11 (experimental)

Existing Xorg desktops now use XShm (with XGetImage fallback), XRandR and XFixes capture, and XTest keyboard/mouse injection. Clipboard sync uses optional `xclip`. Native Wayland remains the default in a Wayland session, even when Xwayland sets DISPLAY. X11 is exercised on isolated Xvfb fixtures; real desktops, GPU encoding, audio and end-to-end browser streaming still need validation. Virtual displays, native drag-and-drop, display wake, idle inhibition and composed-text injection are not implemented for X11.

### Not Supported

- Legacy distributions without PipeWire and `xdg-desktop-portal`.

## Requesting New Distros or Compositors

To keep issues organized, please upvote or comment on the pinned **[Linux Support Tracking Issue (#1)](https://github.com/LewisOrton/tailremote/issues/1)** for additional distributions, package formats (`.rpm`, Nix, Flatpak), Wayland compositors, or architectures. Open a separate issue only for concrete bugs on **Tested & Supported** setups above.

## Build from source

Requires CMake 3.20+, Ninja, pkg-config, a C11 compiler, Wayland development headers (`wayland-protocols`), and OpenSSL (`libssl-dev` / `openssl`). Install PipeWire (`libpipewire-0.3-dev`) for audio/portal capture and `libsystemd` (`libsystemd-dev`) for `xdg-desktop-portal` support, plus `libei` (`libei-dev`) for virtual display input (`libxkbcommon` and `wl-clipboard` are runtime dependencies):

```sh
cmake -S linux -B linux/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build linux/build
```

Run the C contract test suite with:

```sh
ctest --test-dir linux/build --output-on-failure
```

To build native X11 support on Debian/Ubuntu, add `libx11-dev libxext-dev libxfixes-dev libxrandr-dev libxtst-dev` (on Arch: `libx11 libxext libxfixes libxrandr libxtst`). CMake detects these libraries automatically; use `-DTAILREMOTE_ENABLE_X11=OFF` to build Wayland only. Install `xvfb`, `xauth`, and `xclip` (Arch: `xorg-server-xvfb xorg-xauth xclip`) for the isolated tests.

Run the normal CLI host from an existing authenticated X11 session, with its DISPLAY and XAUTHORITY available. If required, select it explicitly with `TAILREMOTE_BACKEND=x11`; use `TAILREMOTE_BACKEND=wayland` to override auto-detection. No root or privileged helper is required. Keep existing host authentication and restrict network exposure.

Web resources are compressed and embedded in the executable by default (requires Python 3 and zlib development headers: `zlib1g-dev` on Debian/Ubuntu or `zlib` on Arch). No adjacent web directory is needed. Pass `--web-dir /path/to/web` to use development resources instead, or configure with `-DTAILREMOTE_EMBED_WEB=OFF` for a disk-only build.

## Standalone foreground host

Run `make` at the repository root to build `build/tinyremoted-linux-amd64` (or arm64). This target does not link the desktop panel, Tailscale management, peer discovery, mDNS, automatic updates, or notification shell. The older CMake `tailremote` target remains available for legacy desktop packages.

```sh
tinyremoted-linux-amd64 --token-file /path/to/token
tinyremoted-linux-amd64 --listen 192.168.1.10 --port 7444 --token-file /path/to/token
```

The default listener is 127.0.0.1:7444. Supply a private IPv4 address explicitly for network access. The server requires a random 8–256-character token (printable ASCII, including punctuation, excluding spaces), sourced from `--token-file` (preferred), `--token`, or `TAILREMOTE_TOKEN`. It never puts the configured token in a URL or browser cookie; successful login issues a random process-local cookie with a 24-hour lifetime. Restart invalidates those cookies. Use only on localhost or a trusted encrypted network; HTTP itself does not encrypt signaling. Stop the foreground process with Ctrl-C. Use `--web-root` for the optional explicit on-disk development override.
