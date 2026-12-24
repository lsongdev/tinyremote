#!/usr/bin/env python3
"""Real foreground host contract; uses only loopback and a disposable environment."""
import contextlib
import http.client
import json
import os
import pathlib
import secrets
import socket
import subprocess
import sys
import tempfile
import time

BINARY = str(pathlib.Path(sys.argv[1]).resolve())
WEB = pathlib.Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None
TOKEN = secrets.token_hex(4)


def request(addr, port, path, method="GET", body=None, headers=None):
    conn = http.client.HTTPConnection(addr, port, timeout=5)
    try:
        conn.request(method, path, body=body, headers=headers or {})
        resp = conn.getresponse()
        return resp.status, dict(resp.getheaders()), resp.read()
    finally:
        conn.close()


def environment(root):
    env = dict(os.environ, HOME=str(root), XDG_RUNTIME_DIR=str(root),
               XDG_CONFIG_HOME=str(root), TAILREMOTE_SETTINGS_PATH=str(root / "settings.json"),
               TAILREMOTE_UPDATE_URL="http://127.0.0.1:1/disabled", PATH=str(root))
    # Test may opt into a disposable Xvfb explicitly, never an ordinary desktop.
    x11_fixture = env.get("TAILREMOTE_TEST_X11") == "1" and env.get("DISPLAY", "").startswith("127.0.0.1:")
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "HYPRLAND_INSTANCE_SIGNATURE",
                "SWAYSOCK", "XDG_SESSION_TYPE", "DBUS_SESSION_BUS_ADDRESS", "TAILREMOTE_BACKEND", "TAILREMOTE_TOKEN"):
        if x11_fixture and key in ("DISPLAY", "XAUTHORITY", "TAILREMOTE_BACKEND"):
            continue
        env.pop(key, None)
    return env


@contextlib.contextmanager
def host(root, source, addr="127.0.0.1", port=None, override=None, token=TOKEN):
    if port is None:
        with socket.socket() as sock:
            sock.bind((addr, 0))
            port = sock.getsockname()[1]
    env = environment(root)
    args = [BINARY, "--listen", addr, "--port", str(port)]
    if source == "env":
        env["TAILREMOTE_TOKEN"] = token
    elif source == "arg":
        args += ["--token", token]
    else:
        file = root / "token"
        file.write_text(token + "\n")
        file.chmod(0o600)
        args += ["--token-file", str(file)]
    if override is not None:
        args += ["--web-root", str(override)]
    with subprocess.Popen(args, cwd=root, env=env, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as proc:
        try:
            for _ in range(100):
                if proc.poll() is not None:
                    raise RuntimeError(f"host exited: {proc.returncode}")
                try:
                    if request(addr, port, "/api/status")[0] == 401:
                        break
                except (OSError, http.client.HTTPException):
                    time.sleep(0.05)
            else:
                raise RuntimeError("host did not listen")
            yield addr, port
        finally:
            proc.terminate()
            try:
                out, err = proc.communicate(timeout=7)
            except subprocess.TimeoutExpired:
                proc.kill()
                out, err = proc.communicate()
                raise AssertionError("host did not stop on SIGTERM")
            assert token.encode() not in out + err, "secret printed"
            assert proc.returncode == 0, f"host exit {proc.returncode}"
            assert f"http://{addr}:{port}".encode() in out


def authenticate(addr, port, token=TOKEN, origin=None):
    status, headers, _ = request(addr, port, "/api/auth", "POST",
                                  json.dumps({"token": token}),
                                  {"Content-Type": "application/json",
                                   "Origin": origin or f"http://{addr}:{port}"})
    assert status == 200, status
    raw = headers["Set-Cookie"]
    assert "HttpOnly" in raw and "SameSite=Strict" in raw and "Max-Age=86400" in raw
    cookie = raw.split(";", 1)[0]
    assert cookie.startswith("tr_auth=") and len(cookie.split("=", 1)[1]) == 64
    assert token not in raw
    return {"Cookie": cookie}


def rejects_cli(root):
    env = environment(root)
    for args in ([], ["--token", "ABC1234"], ["--token", "x" * 257],
                 ["--token", "x" * 15 + " " + "x" * 16], ["--token", TOKEN, "--listen", "0.0.0.0"],
                 ["--token", TOKEN, "--listen", "8.8.8.8"], ["--token", TOKEN, "--port", "1023"],
                 ["--token", TOKEN, "--port", "65536"], ["--token", TOKEN, "--port", "7444x"],
                 ["--token", TOKEN, "--token-file", "unused"], ["--token", TOKEN, "--web-root", "absent"]):
        process = subprocess.run([BINARY] + args, cwd=root, env=env, capture_output=True, timeout=5)
        assert process.returncode != 0, args[:1]
        assert TOKEN.encode() not in process.stdout + process.stderr
    help_result = subprocess.run([BINARY, "--help"], cwd=root, env=env, capture_output=True, timeout=5)
    assert help_result.returncode == 0 and b"127.0.0.1:7444" in help_result.stdout


def main():
    with tempfile.TemporaryDirectory(prefix="tinyremoted-contract-") as tmp:
        root = pathlib.Path(tmp)
        marker = root / "management-executed"
        for executable in ("tailscale", "curl", "notify-send", "systemd-inhibit"):
            path = root / executable
            path.write_text(f"#!/bin/sh\nprintf 'called' > '{marker}'\nexit 1\n")
            path.chmod(0o700)
        rejects_cli(root)
        with host(root, "env") as (addr, port):
            assert not (root / "web").exists()
            assert request(addr, port, "/api/status")[0] == 401
            assert request(addr, port, "/api/auth", "POST", json.dumps({"token": TOKEN}))[0] == 403
            assert request(addr, port, "/api/auth", "POST", json.dumps({"token": TOKEN}), {"Origin": "http://attacker.invalid"})[0] == 403
            assert request(addr, port, "/", headers={"Host": "attacker.invalid"})[0] == 403
            assert request(addr, port, "/?token=" + TOKEN)[0] == 403
            assert request(addr, port, "/t/" + TOKEN)[0] == 403
            assert request(addr, port, "/api/status", headers={"Cookie": "tr_auth=" + TOKEN})[0] == 401
            assert request(addr, port, "/api/auth", "POST", json.dumps({"token": "invalid"}),
                           {"Origin": f"http://{addr}:{port}"})[0] == 401
            cookie = authenticate(addr, port)
            other_cookie = authenticate(addr, port)
            assert cookie != other_cookie
            status, _, body = request(addr, port, "/api/status", headers=cookie)
            assert status == 200 and TOKEN.encode() not in body
            info = json.loads(body)
            assert all(key not in info for key in ("update", "direct", "lan", "wakeablePeers", "omarchy"))
            if os.environ.get("TAILREMOTE_TEST_X11") == "1":
                assert info["screenRecording"] and info["accessibility"] and info["displays"]
                assert not info["virtualDisplays"]
            for path in ("/api/device", "/api/peers", "/api/wake", "/api/direct", "/api/update/install"):
                assert request(addr, port, path, headers=cookie)[0] == 403
            assert request(addr, port, "/api/control-state", "POST", headers=cookie)[0] == 403
            assert request(addr, port, "/api/control-state", headers=cookie)[0] == 200
            if WEB:
                raw_index = (WEB / "index.html").read_bytes()
                assert request(addr, port, "/")[2] == raw_index
                for asset in sorted(WEB.rglob("*")):
                    if asset.is_file():
                        status, headers, body = request(addr, port, "/" + asset.relative_to(WEB).as_posix())
                        assert status == 200 and body == asset.read_bytes(), asset
                        assert headers["X-Content-Type-Options"] == "nosniff"
                assert b"window.__trInitialStatus=" in request(addr, port, "/", headers=cookie)[2]
                assert request(addr, port, "/../secret")[0] == 403
                assert request(addr, port, "/missing.js")[0] == 404
            # Give the former 1s/5s auto-update scheduler a chance to run.
            time.sleep(6)
            assert not marker.exists(), "legacy management was executed"
            for _ in range(5):
                assert request(addr, port, "/api/auth", "POST", json.dumps({"token": "wrong"}),
                               {"Origin": f"http://{addr}:{port}"})[0] == 401
            status, headers, _ = request(addr, port, "/api/auth", "POST", json.dumps({"token": TOKEN}),
                                        {"Origin": f"http://{addr}:{port}"})
            assert status == 429 and "Retry-After" in headers
            assert request(addr, port, "/api/status", headers=cookie)[0] == 200
        # Same startup token, same address/port, old opaque session must be dead.
        with host(root, "file", port=port) as (addr, port):
            assert request(addr, port, "/api/status", headers=cookie)[0] == 401
            assert authenticate(addr, port) != cookie
        override = root / "dev-web"
        override.mkdir()
        (override / "index.html").write_text("<html>development override</html>")
        long_token = "x" * 250 + '@.!+"\\'
        with host(root, "arg", addr="127.0.0.2", override=override, token=long_token) as (addr, port):
            assert request(addr, port, "/")[2] == b"<html>development override</html>"
            assert authenticate(addr, port, long_token)
            try:
                request("127.0.0.1", port, "/")
            except OSError:
                pass
            else:
                raise AssertionError("listener bound beyond the selected address")
        assert not marker.exists()
    print("Standalone CLI, strict token/session auth, embedded assets, explicit binding and no management side effects passed")


if __name__ == "__main__":
    main()
