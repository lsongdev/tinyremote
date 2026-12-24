#!/usr/bin/env python3
"""Native Windows standalone host smoke test, without starting a media session."""
import contextlib
import http.client
import json
import os
import pathlib
import secrets
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

TOKEN = secrets.token_hex(4)


def req(port, path, method="GET", body=None, headers=None, address="127.0.0.1"):
    conn = http.client.HTTPConnection(address, port, timeout=5)
    try:
        conn.request(method, path, body, headers or {})
        response = conn.getresponse()
        return response.status, dict(response.getheaders()), response.read()
    finally:
        conn.close()


def auth(port, token=TOKEN, address="127.0.0.1"):
    status, headers, body = req(port, "/api/auth", "POST", json.dumps({"token": token}),
        {"Origin": f"http://{address}:{port}", "Content-Type": "application/json"}, address)
    assert status == 200, (status, body)
    value = headers["Set-Cookie"]
    cookie = value.split(";", 1)[0]
    assert "HttpOnly" in value and "SameSite=Strict" in value and "Max-Age=86400" in value
    assert cookie.startswith("tr_auth=") and len(cookie.split("=",1)[1]) == 64 and token not in value
    return {"Cookie": cookie}


@contextlib.contextmanager
def launch(binary, cwd, source, port=None, address="127.0.0.1", web=None, token=TOKEN):
    if port is None:
        with socket.socket() as sock:
            sock.bind((address, 0))
            port = sock.getsockname()[1]
    env = dict(os.environ)
    env.pop("TAILREMOTE_TOKEN", None)
    args = [str(binary), "--listen", address, "--port", str(port)]
    if source == "env":
        env["TAILREMOTE_TOKEN"] = token
    elif source == "arg":
        args.extend(["--token", token])
    else:
        file = cwd / "token.txt"
        file.write_text(token + "\n", encoding="ascii")
        args.extend(["--token-file", str(file)])
    if web is not None:
        args.extend(["--web-root", str(web)])
    with subprocess.Popen(args, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          creationflags=subprocess.CREATE_NEW_PROCESS_GROUP) as process:
        try:
            for _ in range(150):
                if process.poll() is not None:
                    raise RuntimeError(f"host exited early: {process.returncode}")
                try:
                    if req(port, "/api/status", address=address)[0] == 401:
                        break
                except (OSError, http.client.HTTPException):
                    pass
                time.sleep(.05)
            else:
                raise RuntimeError("host did not listen")
            yield port
        finally:
            graceful = False
            if process.poll() is None:
                try:
                    process.send_signal(signal.CTRL_BREAK_EVENT)
                    graceful = True
                except OSError:
                    # Some headless CI runners have no console to signal.
                    print("Console control unavailable on runner; terminating test process.")
                    process.terminate()
            try:
                out, err = process.communicate(timeout=15)
            except subprocess.TimeoutExpired:
                process.kill()
                out, err = process.communicate()
                raise AssertionError("host did not stop")
            assert token.encode() not in out + err, "secret printed"
            assert f"http://{address}:{port}".encode() in out, (
                process.returncode, out.decode(errors="replace"), err.decode(errors="replace"))
            if graceful:
                assert process.returncode == 0, process.returncode


def invalid_options(binary, cwd):
    env = dict(os.environ)
    env.pop("TAILREMOTE_TOKEN", None)
    for args in ([], ["--token", "1234567"], ["--token", "x"*257],
                 ["--token", "x"*15+" "+"x"*16], ["--token", TOKEN, "--listen", "0.0.0.0"],
                 ["--token", TOKEN, "--listen", "8.8.8.8"], ["--token", TOKEN, "--port", "1023"],
                 ["--token", TOKEN, "--port", "65536"], ["--token", TOKEN, "--port", "7444x"],
                 ["--token", TOKEN, "--token-file", "unused"],
                 ["--token", TOKEN, "--web-root", "missing"]):
        result = subprocess.run([str(binary)] + args, cwd=cwd, env=env, capture_output=True, timeout=10)
        assert result.returncode != 0, args[:1]
        assert TOKEN.encode() not in result.stdout + result.stderr
    result = subprocess.run([str(binary), "--help"], cwd=cwd, env=env, capture_output=True, timeout=10)
    assert result.returncode == 0 and b"127.0.0.1:7444" in result.stdout


def main(binary, web):
    with tempfile.TemporaryDirectory(prefix="tinyremoted-host-") as path:
        root = pathlib.Path(path)
        isolated = root / "relocated.exe"
        shutil.copyfile(binary, isolated)
        cwd = root / "empty"
        cwd.mkdir()
        invalid_options(isolated, cwd)
        with launch(isolated, cwd, "env") as port:
            assert req(port, "/api/status")[0] == 401
            assert req(port, "/api/status", headers={"Cookie": "tr_auth=" + TOKEN})[0] == 401
            assert req(port, "/?token=" + TOKEN)[0] == 403
            assert req(port, "/api/status?token=" + TOKEN)[0] == 401
            assert req(port, "/t/" + TOKEN)[0] == 403
            assert req(port, "/", headers={"Host": "attacker.invalid"})[0] == 403
            assert req(port, "/api/auth", "POST", json.dumps({"token": TOKEN}))[0] == 403
            assert req(port, "/api/auth", "POST", json.dumps({"token": TOKEN}), {"Origin": "http://attacker.invalid"})[0] == 403
            assert req(port, "/api/auth", "POST", json.dumps({"token": "wrong"}), {"Origin": f"http://127.0.0.1:{port}"})[0] == 401
            cookie = auth(port)
            assert auth(port) != cookie
            status, _, body = req(port, "/api/status", headers=cookie)
            assert status == 200 and TOKEN.encode() not in body
            info = json.loads(body)
            assert info["platform"] == "windows" and info["localSettings"] is False
            assert all(k not in info for k in ("update", "direct", "lan", "wakeablePeers"))
            assert req(port, "/api/control-state", headers=cookie)[0] == 200
            assert req(port, "/api/control-state", "POST", headers=cookie)[0] == 403
            for route in ("/api/peers", "/api/device", "/api/wake", "/api/update/install", "/api/direct"):
                assert req(port, route, headers=cookie)[0] == 403
            for asset in sorted(web.rglob("*")):
                if not asset.is_file():
                    continue
                status, headers, data = req(port, "/" + asset.relative_to(web).as_posix())
                assert status == 200 and data == asset.read_bytes(), asset
                assert headers["X-Content-Type-Options"] == "nosniff"
                if asset.suffix == ".json":
                    assert headers["Content-Type"].startswith("application/json")
                if asset.suffix == ".webmanifest":
                    assert headers["Content-Type"].startswith("application/manifest+json")
            index = (web / "index.html").read_bytes()
            assert req(port, "/")[2] == index
            assert req(port, "/display/example")[2] == index
            assert b"window.__trInitialStatus=" in req(port, "/", headers=cookie)[2]
            status, headers, data = req(port, "/style.css", "HEAD")
            assert status == 200 and not data
            assert int(headers["Content-Length"]) == (web / "style.css").stat().st_size
            assert req(port, "/../secret")[0] in (403, 404)
            assert req(port, "/missing.js")[0] == 404
            for _ in range(5):
                assert req(port, "/api/auth", "POST", '{"token":"bad"}',
                           {"Origin": f"http://127.0.0.1:{port}"})[0] == 401
            status, headers, _ = req(port, "/api/auth", "POST", json.dumps({"token": TOKEN}),
                                     {"Origin": f"http://127.0.0.1:{port}"})
            assert status == 429 and "Retry-After" in headers
            assert req(port, "/api/status", headers=cookie)[0] == 200
        with launch(isolated, cwd, "file", port=port) as next_port:
            assert req(next_port, "/api/status", headers=cookie)[0] == 401
            assert auth(next_port) != cookie
        override = cwd / "Web"
        override.mkdir()
        (override / "index.html").write_text("disk override", encoding="ascii")
        long_token = "x" * 250 + '@.!+"\\'
        with launch(isolated, cwd, "arg", token=long_token) as next_port:
            assert req(next_port, "/")[2] == index
            assert auth(next_port, long_token)
        with launch(isolated, cwd, "arg", web=override) as next_port:
            assert req(next_port, "/")[2] == b"disk override"
            assert req(next_port, "/style.css")[0] == 404
        # Win32 binding only the explicitly selected loopback address; no wildcard listener.
        with launch(isolated, cwd, "arg", address="127.0.0.2") as next_port:
            assert req(next_port, "/", address="127.0.0.2")[0] == 200
            try:
                req(next_port, "/")
            except OSError:
                pass
            else:
                raise AssertionError("listener bound to more than selected private address")
    print("Windows standalone token/session auth, embedded assets, exact address binding and CLI passed")


if __name__ == "__main__":
    main(pathlib.Path(sys.argv[1]).resolve(), pathlib.Path(sys.argv[2]).resolve())
