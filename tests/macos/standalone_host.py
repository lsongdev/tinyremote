#!/usr/bin/env python3
"""Loopback-only standalone host smoke test; never creates a media session.

Pass --virtual-display on a logged-in Mac to temporarily create/resize/delete
a portrait virtual monitor. This is opt-in because it changes display topology.
"""
import json
import os
import pathlib
import secrets
import signal
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from urllib.parse import quote

root = pathlib.Path(__file__).resolve().parents[2]
binary = pathlib.Path(sys.argv[1]).resolve()
virtual_test = '--virtual-display' in sys.argv[2:]
# Exercise the distributed executable directly, including automatic sibling web assets.
standalone = binary.name == 'tinyremoted' or binary.name.startswith('tinyremoted-')
base = [str(binary)] if standalone or (binary.parent / 'web' / 'index.html').is_file() else [str(binary), 'serve', '--web-root', str(root / 'web')]
env = dict(os.environ)
env.pop('TAILREMOTE_TOKEN', None)
# Exercise only help and rejection paths; never start the privileged input helper.
if standalone:
    result = subprocess.run([str(binary), 'input', '--help'], env=env, capture_output=True, timeout=5)
    assert result.returncode == 0 and b'input' in result.stdout
    result = subprocess.run([str(binary), 'input', '--unexpected'], env=env, capture_output=True, timeout=5)
    assert result.returncode == 2
    if os.geteuid() != 0:
        result = subprocess.run([str(binary), 'input'], env=env, capture_output=True, timeout=5)
        assert result.returncode == 1 and b'administrator authorization' in result.stderr
token = secrets.token_hex(2) + '@.!+'
check = subprocess.run(base[:1] + ([] if standalone else ['serve']) + ['permissions', '--check'], env=env, capture_output=True, timeout=5)
assert check.returncode in (0, 1) and b'Screen capture:' in check.stdout and b'Keyboard and mouse:' in check.stdout
for args in ([], ['--token', '1234567'], ['--token', 'abcd efgh'], ['--token', token, '--listen', '0.0.0.0'],
             ['--token', token, '--listen', '203.0.113.2']):
    result = subprocess.run(base + args, env=env, capture_output=True, timeout=5)
    assert result.returncode == 2, 'unsafe options accepted'

with socket.socket() as s:
    s.bind(('127.0.0.1', 0))
    port = s.getsockname()[1]
url = f'http://127.0.0.1:{port}'
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def request(path, data=None, cookie=None, origin=None, method=None):
    headers = {}
    if data is not None:
        headers['Content-Type'] = 'application/json'
    if cookie:
        headers['Cookie'] = cookie
    if origin:
        headers['Origin'] = origin
    req = urllib.request.Request(url + path, headers=headers, method=method,
                                 data=None if data is None else json.dumps(data).encode())
    try:
        with opener.open(req, timeout=3) as response:
            return response.status, response.headers, response.read()
    except urllib.error.HTTPError as exc:
        return exc.code, exc.headers, exc.read()


with tempfile.TemporaryDirectory() as tempdir:
    if virtual_test:
        # Keep the test Host's display settings separate from the real service.
        env.update(HOME=tempdir, CFFIXED_USER_HOME=tempdir)
    path = pathlib.Path(tempdir) / 'token'
    path.write_text(token + '\n')
    path.chmod(0o600)
    with tempfile.TemporaryFile(mode='w+') as log:
        proc = subprocess.Popen(base + ['--port', str(port), '--token-file', str(path), '--no-permission-prompt'],
                                env=env, cwd=tempdir, stdout=log, stderr=log)
        try:
            for _ in range(60):
                assert proc.poll() is None, 'host exited before listening'
                try:
                    status, _, body = request('/')
                    break
                except (OSError, urllib.error.URLError):
                    time.sleep(.1)
            else:
                raise AssertionError('host did not listen')
            assert status == 200 and b'authForm' in body
            assert request('/style.css')[0] == 200
            assert request('/app.js')[0] == 200
            assert request('/favicon-missing.png')[0] == 404
            assert request('/api/device')[0] == 401
            assert request('/api/offer', {}, origin=url)[0] == 401
            assert request('/api/auth', {'token': token}, origin='http://example.org')[0] == 403
            assert request('/api/auth', {'token': 'wrong'}, origin=url)[0] == 401
            assert not request('/?token=' + quote(token, safe=''))[1].get('Set-Cookie')
            status, headers, _ = request('/api/auth', {'token': token}, origin=url)
            assert status == 200
            cookie = headers['Set-Cookie']
            assert 'HttpOnly' in cookie and 'Max-Age' not in cookie and token not in cookie
            assert request('/api/device', cookie='tr_direct=' + token)[0] == 401
            cookie = cookie.split(';')[0]
            assert request('/api/device', cookie=cookie)[0] == 200
            status, _, body = request('/api/status', cookie=cookie)
            assert status == 200
            state = json.loads(body)
            assert state['direct']['enabled'] and state['direct']['listening']
            assert not state['launchAtLogin']
            assert request('/api/update/install', {}, cookie=cookie, origin=url)[0] == 403
            assert request('/api/peers', cookie=cookie)[0] == 403
            if virtual_test:
                physical = {d['id']: (d['width'], d['height']) for d in state['displays'] if not d['isVirtual']}
                status, _, body = request('/api/displays', {'width': 640, 'height': 1292, 'hiDPI': True},
                                          cookie=cookie, origin=url)
                assert status == 200, body
                virtual = json.loads(body)
                try:
                    assert virtual['isVirtual']
                    assert (virtual['width'], virtual['height'], virtual['pixelWidth'], virtual['pixelHeight']) == (640, 1292, 1280, 2584)
                    status, _, body = request('/api/displays/' + virtual['id'] + '/mode',
                                              {'width': 1292, 'height': 640, 'hiDPI': True},
                                              cookie=cookie, origin=url)
                    assert status == 200, body
                    resized = json.loads(body)
                    assert (resized['width'], resized['height'], resized['pixelWidth'], resized['pixelHeight']) == (1292, 640, 2584, 1280)
                finally:
                    assert request('/api/displays/' + virtual['id'], cookie=cookie, origin=url, method='DELETE')[0] == 200
                # WindowServer removes the disconnected monitor asynchronously.
                for _ in range(30):
                    status, _, body = request('/api/status', cookie=cookie)
                    assert status == 200
                    displays = json.loads(body)['displays']
                    if all(not d['isVirtual'] for d in displays) and {d['id']: (d['width'], d['height']) for d in displays} == physical:
                        break
                    time.sleep(.1)
                else:
                    raise AssertionError('physical display geometry was not restored')
                print('Virtual display portrait, landscape, deletion and physical display restoration passed')
            assert request('/api/auth', {'token': token}, origin=url)[0] == 200
            for _ in range(5):
                assert request('/api/auth', {'token': 'bad-test'}, origin=url)[0] == 401
            status, headers, _ = request('/api/auth', {'token': token}, origin=url)
            assert status == 429 and headers.get('Retry-After')
        finally:
            if proc.poll() is None:
                proc.send_signal(signal.SIGTERM)
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
                    raise AssertionError('host did not shut down')
            log.seek(0)
            assert token not in log.read(), 'secret logged by host'
            assert proc.returncode == 0
print('Standalone unauthenticated / authenticated HTTP and graceful shutdown passed')
