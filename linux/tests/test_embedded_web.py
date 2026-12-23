#!/usr/bin/env python3
"""Exercise an embedded host with no desktop or on-disk web resources."""
import contextlib
import http.client
import os
import pathlib
import secrets
import socket
import subprocess
import sys
import tempfile
import time


@contextlib.contextmanager
def start_host(binary, root, override=None):
    # Do not contact real update services, Tailscale, or the user's desktop.
    env = dict(os.environ, HOME=str(root), XDG_RUNTIME_DIR=str(root),
               XDG_CONFIG_HOME=str(root), PATH="/nonexistent",
               TAILREMOTE_SETTINGS_PATH=str(root / "settings.json"),
               TAILREMOTE_UPDATE_URL="http://127.0.0.1:1/disabled.json")
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "HYPRLAND_INSTANCE_SIGNATURE",
                "SWAYSOCK", "XDG_SESSION_TYPE", "DBUS_SESSION_BUS_ADDRESS", "TAILREMOTE_BACKEND"):
        env.pop(key, None)
    token = secrets.token_hex(12)
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    args = [binary, "up", "--direct", "--port", str(port), "--token", token, "--no-serve"]
    if override is not None:
        args += ["--web-dir", str(override)]
    with subprocess.Popen(args, cwd=root, env=env, stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL) as proc:
        try:
            for _ in range(100):
                if proc.poll() is not None:
                    raise RuntimeError(f"host exited: {proc.returncode}")
                try:
                    if request(port, "/api/status")[0] == 401:
                        break
                except (OSError, http.client.HTTPException):
                    time.sleep(0.05)
            else:
                raise RuntimeError("host did not listen")
            yield port, token
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


def request(port, path, method="GET", body=None, headers=None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    try:
        conn.request(method, path, body=body, headers=headers or {})
        resp = conn.getresponse()
        return resp.status, dict(resp.getheaders()), resp.read()
    finally:
        conn.close()


def main(binary, web):
    index = (web / "index.html").read_bytes()
    mime = {".html": "text/html", ".js": "application/javascript", ".css": "text/css",
            ".json": "application/json", ".png": "image/png", ".svg": "image/svg+xml",
            ".webmanifest": "application/manifest+json"}
    with tempfile.TemporaryDirectory(prefix="tailremote-embedded-test-") as tmp:
        root = pathlib.Path(tmp)
        assert not (root / "web").exists()
        with start_host(binary, root) as (port, token):
            for asset in sorted(web.rglob("*")):
                if not asset.is_file():
                    continue
                status, headers, body = request(port, "/" + asset.relative_to(web).as_posix())
                assert status == 200, asset
                assert body == asset.read_bytes(), asset
                assert headers["Content-Type"].startswith(mime.get(asset.suffix, "application/octet-stream")), asset
                assert headers["X-Content-Type-Options"] == "nosniff"
            status, headers, body = request(port, "/")
            assert status == 200 and body == index and b"window.__trInitialStatus=" not in body
            assert headers["X-Frame-Options"] == "DENY"
            assert request(port, "/display/example")[2] == index
            assert request(port, "/unknown.js")[0] == 404
            assert request(port, "/../secret")[0] == 403
            assert request(port, "/%2e%2e/secret")[0] in (403, 404)
            status, headers, body = request(port, "/style.css", "HEAD")
            assert status == 200 and body == b""
            assert int(headers["Content-Length"]) == (web / "style.css").stat().st_size
            assert request(port, "/api/status")[0] == 401
            status, headers, _ = request(port, "/api/auth", "POST",
                 '{"token":"' + token + '"}',
                 {"Content-Type": "application/json", "Origin": f"http://127.0.0.1:{port}"})
            assert status == 200
            cookie = headers["Set-Cookie"].split(";", 1)[0]
            status, headers, body = request(port, "/", headers={"Cookie": cookie})
            assert status == 200 and b"window.__trInitialStatus=" in body
            assert headers["Cache-Control"] == "no-store"
            assert request(port, "/api/status", headers={"Cookie": cookie})[0] == 200

        # Embedded mode ignores even a present cwd/web unless explicitly overridden.
        local = root / "web"
        local.mkdir()
        (local / "index.html").write_text("<html>explicit dev override</html>")
        (local / "test.js").write_text("dev")
        with start_host(binary, root) as (port, _):
            assert request(port, "/")[2] == index
            assert request(port, "/test.js")[0] == 404
        with start_host(binary, root, local) as (port, _):
            assert request(port, "/")[2] == b"<html>explicit dev override</html>"
            assert request(port, "/test.js")[2] == b"dev"
            assert request(port, "/style.css")[0] == 404
    print("Embedded assets, nested paths, MIME, HEAD, authorization, traversal and explicit override passed")


if __name__ == "__main__":
    main(str(pathlib.Path(sys.argv[1]).resolve()), pathlib.Path(sys.argv[2]).resolve())
