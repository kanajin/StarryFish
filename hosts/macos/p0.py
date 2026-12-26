"""Synthetic loopback-only engine probe. No live accounts or system proxy changes."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from socketserver import ThreadingTCPServer, BaseRequestHandler
from urllib.parse import urlsplit
import json
import socket
import subprocess
import tempfile
import threading
import time
import resource
import os
import signal
import base64
import ssl
import hashlib
import stat
from build import APP, BUILD, prepare, verify_bundle
from checks.websocket_fixture import serve as websocket_fixture
from checks.process_lifecycle import wait_owned_session_exit


class HTTP(BaseHTTPRequestHandler):
    def do_GET(self):
        parsed = urlsplit(self.path)
        if parsed.hostname not in (None, 'fixture.starryfish.invalid', 'child.fixture.invalid'):
            self.send_error(403)
            return
        if parsed.path in ('/ws', '/ws-fail'):
            self.server.routes.append(parsed.path)
            if parsed.path == '/ws-fail':
                self.send_error(403)
            else:
                websocket_fixture(self)
            return
        if parsed.path not in ('/direct', '/http', '/pac', '/socks', '/auth', '/tls', '/slow', '/download', '/download-cancel',
                              '/security', '/popup', '/storage-boundary', '/cors', '/csp-blocked', '/cd/old', '/cd/new', '/capture-worker.js', '/capture-frame', '/capture-data', '/capture-slow'):
            self.send_error(404)
            return
        if self.server.is_proxy and parsed.path == '/auth':
            expected = 'Basic ' + base64.b64encode(b'synthetic-user:synthetic-password').decode()
            if self.headers.get('Proxy-Authorization') != expected:
                self.server.routes.append('/auth-challenge')
                self.send_response(407)
                self.send_header('Proxy-Authenticate', 'Basic realm="StarryFish synthetic"')
                self.send_header('Content-Length', '0')
                self.end_headers()
                return
        self.server.routes.append(parsed.path)
        if parsed.path in ('/capture-worker.js', '/capture-frame', '/capture-data', '/capture-slow'):
            from urllib.parse import parse_qs
            role = parse_qs(parsed.query).get('slot', [''])[0]
            endpoint = 'ws://fixture.starryfish.invalid:' + str(self.server.server_port)
            socket_script = ("const socket=()=>{const s=new WebSocket('" + endpoint + "/ws?token=synthetic-secret');s.onopen=()=>{s.send(JSON.stringify({skill_cd:2,token:'synthetic-secret'}));s.send(new Uint8Array([1,2,3]));};s.onmessage=()=>{};const bad=new WebSocket('" + endpoint + "/ws-fail?token=synthetic-secret');bad.onerror=()=>{};};")
            if parsed.path == '/capture-worker.js' and role in ('one', 'two', 'nested'):
                body = (socket_script + "let child;onmessage=async e=>{if(e.data==='socket'){socket();return;}if(e.data==='nest'){child=new Worker('/capture-worker.js?slot=nested');return;}if(e.data==='slow'){await fetch('/capture-slow?token=synthetic-secret');return;}if(child)child.postMessage('start');await fetch('/capture-data?slot=" + role + "&token=synthetic-secret').then(r=>r.json());};").encode()
                mime = 'application/javascript'
            elif parsed.path == '/capture-frame':
                body = ("<!doctype html><title>Child fixture</title><script>" + socket_script + "onmessage=async e=>{if(e.data==='socket'){socket();return;}if(e.data==='start')await fetch('/capture-data?slot=frame&token=synthetic-secret').then(r=>r.json());};</script>").encode()
                mime = 'text/html'
            elif parsed.path == '/capture-data' and role in ('one', 'two', 'nested', 'frame', 'root', 'old-session', 'after-session', 'after-navigation', 'after-reconnect'):
                body = json.dumps({'fixture': role, 'token': 'synthetic-secret'}).encode()
                mime = 'application/json'
            elif parsed.path == '/capture-slow':
                body = b'{"token":"synthetic-secret","late":true}'
                mime = 'application/json'
            else:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header('Content-Type', mime)
            self.send_header('Content-Length', str(len(body)))
            self.send_header('Cache-Control', 'no-store')
            self.end_headers()
            try:
                if parsed.path == '/capture-slow':
                    self.wfile.write(body[:1])
                    self.wfile.flush()
                    time.sleep(0.5)
                    body = body[1:]
                self.wfile.write(body)
            except (BrokenPipeError, ConnectionResetError):
                pass
            return
        if parsed.path in ('/cd/old', '/cd/new'):
            if parsed.path == '/cd/old':
                time.sleep(0.4)
            remaining = 3 if parsed.path == '/cd/old' else 9
            body = json.dumps({'ability': {'synthetic': {'pos': 0, 'list': {'1': [{'ability-recast': remaining}]}}}}).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Content-Length', str(len(body)))
            self.send_header('Cache-Control', 'no-store')
            self.end_headers()
            self.wfile.write(body)
            return
        if parsed.path in ('/security', '/popup', '/storage-boundary', '/cors', '/csp-blocked'):
            body = b'<!doctype html><meta charset="utf-8"><title>Synthetic security fixture</title><p>Local fixture</p>'
            self.send_response(200)
            self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if parsed.path in ('/download', '/download-cancel'):
            body = b'starryfish-synthetic-download'
            self.send_response(200)
            self.send_header('Content-Type', 'application/octet-stream')
            self.send_header('Content-Disposition', 'attachment; filename="../../outside.bin"')
            self.send_header('Content-Length', str(len(body) if parsed.path == '/download' else 1024 * 1024))
            self.end_headers()
            try:
                self.wfile.write(body)
                if parsed.path == '/download-cancel':
                    self.wfile.flush()
                    time.sleep(1)
                    self.wfile.write(b'x' * (1024 * 1024 - len(body)))
            except (BrokenPipeError, ConnectionResetError):
                pass
            return
        if parsed.path == '/slow':
            time.sleep(2)
        body = b'starryfish-synthetic-proxy' if self.server.is_proxy else b'starryfish-synthetic-direct'
        self.send_response(200)
        self.send_header('Content-Type', 'text/plain')
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-store')
        self.send_header('Access-Control-Allow-Origin', '*')
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass
    def log_message(self, *_):
        pass


class SOCKS(BaseRequestHandler):
    def read(self, size):
        result = b''
        while len(result) < size:
            part = self.request.recv(size - len(result))
            if not part:
                raise ConnectionError('short fixture request')
            result += part
        return result
    def handle(self):
        self.request.settimeout(5)
        try:
            version, count = self.read(2)
            if version != 5 or 0 not in self.read(count):
                return
            self.request.sendall(b'\x05\x00')
            version, command, reserved, kind = self.read(4)
            if (version, command, reserved, kind) != (5, 1, 0, 3):
                return
            host = self.read(self.read(1)[0]).decode('ascii')
            port = int.from_bytes(self.read(2), 'big')
            if host != 'fixture.starryfish.invalid' or port != self.server.origin_port:
                return
            self.request.sendall(b'\x05\x00\x00\x01\x7f\x00\x00\x01\x00\x00')
            request = b''
            while b'\r\n\r\n' not in request and len(request) <= 8192:
                request += self.read(1)
            if not request.startswith(b'GET /socks HTTP/1.1\r\n'):
                return
            self.server.routes.append('/socks')
            body = b'starryfish-synthetic-socks'
            self.request.sendall(b'HTTP/1.1 200 OK\r\nContent-Length: ' + str(len(body)).encode() +
                b'\r\nContent-Type: text/plain\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n' + body)
        except (OSError, ValueError, ConnectionError):
            return


def servers(tls_context):
    for _ in range(40):
        origin = ThreadingHTTPServer(('127.0.0.1', 0), HTTP)
        port = origin.server_port
        if port > 65531:
            origin.server_close()
            continue
        proxy = socks = tls = None
        try:
            proxy = ThreadingHTTPServer(('127.0.0.1', port + 1), HTTP)
            socks = ThreadingTCPServer(('127.0.0.1', port + 2), SOCKS)
            tls = ThreadingHTTPServer(('127.0.0.1', port + 3), HTTP)
            tls.socket = tls_context.wrap_socket(tls.socket, server_side=True)
            tls.is_proxy = False
            origin.is_proxy = False
            proxy.is_proxy = True
            socks.origin_port = port
            for server in (origin, proxy, socks, tls):
                server.routes = []
                server.daemon_threads = True
            return origin, proxy, socks, tls
        except OSError:
            origin.server_close()
            for server in (proxy, socks, tls):
                if server:
                    server.server_close()
    raise RuntimeError('cannot allocate fixture ports')


def run_phase(root, phase, fixtures):
    started = time.monotonic()
    route_starts = [len(server.routes) for server in fixtures]
    checker = BUILD / 'native/ClosedLocalStorageChecks'
    sqlite_checker = BUILD / 'native/ClosedSqliteChecks'
    cookie_checker = BUILD / 'native/ClosedCookieChecks'
    if not checker.is_file() or not sqlite_checker.is_file() or not cookie_checker.is_file():
        raise ValueError('build the closed storage checkers first')
    process = subprocess.Popen([str(APP / 'Contents/MacOS/StarryFishP0'), str(root),
                                str(fixtures[0].server_port), phase], stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, text=True, start_new_session=True)
    local_store = root / 'Default/Local Storage/leveldb'
    live_reader_rejected = False
    sqlite_lock_observed = None
    deadline = time.monotonic() + 10
    while process.poll() is None and time.monotonic() < deadline:
        if not live_reader_rejected and (local_store / 'LOCK').is_file():
            try:
                check = subprocess.run([str(checker), str(root), str(fixtures[0].server_port), 'busy', str(process.pid)],
                                       capture_output=True, timeout=5)
            except subprocess.TimeoutExpired:
                break
            if check.returncode == 0:
                live_reader_rejected = True
        if sqlite_lock_observed is None and (root / 'Default/Cookies').is_file():
            try:
                check = subprocess.run([str(sqlite_checker), str(root), 'observe', str(process.pid)], capture_output=True, timeout=5)
            except subprocess.TimeoutExpired:
                break
            if check.returncode == 0:
                for line in check.stdout.decode(errors='strict').splitlines():
                    if line in ('SQLITE posix_lock_observed=0', 'SQLITE posix_lock_observed=1'):
                        sqlite_lock_observed = line.endswith('=1')
        if live_reader_rejected and sqlite_lock_observed is not None:
            break
        time.sleep(0.05)
    timed_out = False
    try:
        stdout, stderr = process.communicate(timeout=55)
    except subprocess.TimeoutExpired:
        timed_out = True
        os.killpg(process.pid, signal.SIGTERM)
        try:
            stdout, stderr = process.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            stdout, stderr = process.communicate(timeout=3)
    observations = {}
    for line in stdout.splitlines():
        if line.startswith('P0 ') and '=' in line:
            key, value = line[3:].split('=', 1)
            if value in ('0', '1'):
                observations[key] = observations.get(key, True) and value == '1'
            elif key == 'load_error_code':
                observations[key] = int(value)
    observations['closed_local_storage_live_rejected'] = live_reader_rejected
    observations['closed_local_storage_read'] = False
    observations['closed_local_storage_source_unchanged'] = False
    observations['sqlite_lock_observation_completed'] = sqlite_lock_observed is not None
    observations['sqlite_active_posix_lock_observed'] = sqlite_lock_observed
    observations['closed_sqlite_cookie_read'] = False
    observations['closed_cookie_logical_values'] = False
    observations['closed_cookie_no_login_projection'] = False
    session = wait_owned_session_exit(process.pid)
    observations['owned_session_exited'] = session['verified']
    if process.returncode == 0 and not timed_out and session['verified']:
        def source_identity():
            files = {}
            for path in local_store.iterdir():
                info = path.lstat()
                if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
                    raise ValueError('unexpected synthetic local storage entry')
                files[path.name] = (info.st_dev, info.st_ino, info.st_uid, info.st_mode, info.st_nlink,
                                    info.st_size, info.st_mtime_ns, info.st_ctime_ns, hashlib.sha256(path.read_bytes()).hexdigest())
            return files
        before = source_identity()
        try:
            check = subprocess.run([str(checker), str(root), str(fixtures[0].server_port), 'closed'], capture_output=True, timeout=15)
        except subprocess.TimeoutExpired:
            check = None
        observations['closed_local_storage_read'] = check is not None and check.returncode == 0
        observations['closed_local_storage_source_unchanged'] = bool(before) and before == source_identity()
        if check is not None and check.returncode:
            print('P0 closed local storage reader failed:', check.stderr.decode(errors='replace')[:160])
        try:
            check = subprocess.run([str(sqlite_checker), str(root), 'closed'], capture_output=True, timeout=15)
        except subprocess.TimeoutExpired:
            check = None
        observations['closed_sqlite_cookie_read'] = check is not None and check.returncode == 0
        if check is not None and check.returncode:
            print('P0 closed SQLite reader failed:', check.stderr.decode(errors='replace')[:160])
        try:
            check = subprocess.run([str(cookie_checker), str(root), 'closed'], capture_output=True, timeout=15)
        except subprocess.TimeoutExpired:
            check = None
        observations['closed_cookie_logical_values'] = check is not None and check.returncode == 0
        observations['closed_cookie_no_login_projection'] = check is not None and check.returncode == 0
        if check is not None and check.returncode:
            print('P0 logical Cookie reader failed:', check.stderr.decode(errors='replace')[:160])
    required = ('runtime_chrome', 'network_enable', 'extension_ready', 'extension', 'worker', 'direct', 'http',
                'pac', 'socks', 'restore', 'response_body', 'custom', 'authentication', 'profile_state', 'cookie_state', 'appkit_window', 'tls', 'cancellation',
                'tls_certificate_rejected', 'cancellation_event', 'canceled_body_unavailable', 'renderer_file_denied',
                'storage_native_persistence', 'storage_native_write', 'storage_native_roundtrip',
                'storage_page_api_interop', 'storage_page_write_readback', 'storage_native_remove',
                'storage_native_remove_readback', 'storage_unknown_extension_rejected',
                'storage_invalid_area_rejected', 'storage_web_target_rejected',
                'dom_storage_direct_route', 'dom_storage_persistence', 'dom_storage_write', 'dom_storage_roundtrip',
                'dom_storage_remove', 'dom_storage_remove_readback', 'dom_storage_restore',
                'dom_storage_restore_readback', 'dom_storage_page_interop', 'dom_storage_foreign_origin_rejected',
                'closed_local_storage_live_rejected', 'closed_local_storage_read', 'closed_local_storage_source_unchanged',
                'sqlite_lock_observation_completed', 'closed_sqlite_cookie_read',
                'closed_cookie_logical_values', 'closed_cookie_no_login_projection', 'owned_session_exited',
                'download_complete', 'download_canceled', 'download_bytes', 'download_scope',
                'cooldown_ready', 'cooldown_response_order', 'cooldown_reset', 'cooldown_pending_reset',
                'websocket_capture', 'websocket_wire', 'child_capture', 'child_detach', 'child_websocket_capture', 'child_websocket_wire', 'capture_session_race', 'capture_navigation', 'capture_reconnect_fixture',
                'web_cors_csp', 'csp_request_absent', 'cors_request_present', 'popup_admitted', 'popup_context', 'popup_opener_cookie', 'shutdown_clean')
    downloads = root / ('Downloads-' + phase)
    completed = downloads / 'complete.bin'
    observations['download_bytes'] = (completed.is_file() and not completed.is_symlink() and
                                       completed.read_bytes() == b'starryfish-synthetic-download')
    observations['download_scope'] = downloads.is_dir() and {p.name for p in downloads.iterdir()} == {'complete.bin'}
    routes = [list(server.routes[start:]) for server, start in zip(fixtures, route_starts)]
    observations['dom_storage_direct_route'] = '/storage-boundary' in routes[0] and '/storage-boundary' not in routes[1]
    observations['csp_request_absent'] = '/csp-blocked' not in routes[0]
    observations['cors_request_present'] = '/cors' in routes[1]
    observations['websocket_wire'] = all(route in routes[0] for route in ('/ws', '/ws-client-text', '/ws-client-binary', '/ws-closed', '/ws-fail')) and '/ws-fixture-failed' not in routes[0]
    observations['child_websocket_wire'] = all(routes[0].count(route) == 3 for route in ('/ws', '/ws-client-text', '/ws-client-binary', '/ws-closed', '/ws-fail')) and '/ws-fixture-failed' not in routes[0]
    passed = process.returncode == 0 and not timed_out and not observations.get('timeout', False) and all(
        observations.get(key) for key in required)
    if phase == 'fresh':
        passed = passed and observations.get('cookie_write', False)
    if phase == 'local-restored':
        passed = passed and observations.get('dom_storage_restored_initial', False) and observations.get('cookie_write', False)
    if phase == 'cookie-restored':
        passed = passed and all(observations.get(key) for key in ('cookie_restored_initial', 'cookie_restored_initial_persistent', 'cookie_restored_initial_session')) and 'cookie_write' not in observations
    report = {'schema': 1, 'phase': phase, 'fixture': 'synthetic-loopback-only',
              'key_storage': 'mock-keychain-test-only', 'passed': passed,
              'returncode': process.returncode, 'observations': observations,
              'session_exit': session,
              'elapsed_seconds': round(time.monotonic() - started, 2),
              'bundle_bytes': sum(p.stat().st_size for p in APP.rglob('*') if p.is_file() and not p.is_symlink()),
              'child_maxrss_bytes': resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss,
              'routes': routes,
              'not_verified': ['production-keychain-encryption', 'download-user-destination', 'official-account-login', 'capture-navigation-races', 'cache', 'full-sandbox-audit']}
    (BUILD / ('p0-' + root.name + '-' + phase + '.json')).write_text(json.dumps(report, indent=2) + '\n')
    # Diagnostics are from this synthetic process only and remain ignored.
    (BUILD / 'p0-stderr.txt').write_text(stderr)
    print(json.dumps(report, indent=2))
    return report


def bootstrap_cookies(root, port):
    started = time.monotonic()
    process = subprocess.Popen([str(APP / 'Contents/MacOS/StarryFishP0'), str(root), str(port), 'cookie-bootstrap'],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, start_new_session=True)
    timed_out = False
    try:
        stdout, stderr = process.communicate(timeout=30)
    except subprocess.TimeoutExpired:
        timed_out = True
        os.killpg(process.pid, signal.SIGTERM)
        try:
            stdout, stderr = process.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            stdout, stderr = process.communicate(timeout=3)
    ready = root / 'cookie-bootstrap-ready'
    session = wait_owned_session_exit(process.pid)
    passed = (not timed_out and process.returncode == 0 and session['verified'] and 'P0 shutdown_clean=1' in stdout.splitlines() and
              ready.is_file() and not ready.is_symlink() and
              ready.read_bytes() == b'StarryFish synthetic empty Cookie bootstrap v1\n')
    report = {'passed': passed, 'returncode': process.returncode, 'timed_out': timed_out,
              'session_exit': session,
              'elapsed_seconds': round(time.monotonic() - started, 2)}
    (BUILD / 'p0-cookie-bootstrap-stderr.txt').write_text(stderr)
    print('P0 Cookie bootstrap:', json.dumps(report))
    return report


def main():
    prepare()
    receipt = verify_bundle()
    checker = BUILD / 'native/ClosedLocalStorageChecks'
    checker_sha256 = hashlib.sha256(checker.read_bytes()).hexdigest()
    sqlite_checker = BUILD / 'native/ClosedSqliteChecks'
    sqlite_checker_sha256 = hashlib.sha256(sqlite_checker.read_bytes()).hexdigest()
    cookie_checker = BUILD / 'native/ClosedCookieChecks'
    cookie_checker_sha256 = hashlib.sha256(cookie_checker.read_bytes()).hexdigest()
    certificate_dir = tempfile.TemporaryDirectory(prefix='p0-certificate-', dir=BUILD)
    cert_root = Path(certificate_dir.name)
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                    '-subj', '/CN=fixture.starryfish.invalid', '-keyout', str(cert_root / 'key.pem'),
                    '-out', str(cert_root / 'certificate.pem')], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.load_cert_chain(cert_root / 'certificate.pem', cert_root / 'key.pem')
    fixtures = servers(tls)
    for server in fixtures:
        threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        a = Path(tempfile.mkdtemp(prefix='p0-', dir=BUILD)).resolve()
        runs = [run_phase(a, 'fresh', fixtures)]
        if runs[-1]['passed']:
            runs.append(run_phase(a, 'resume', fixtures))
        if len(runs) == 2 and runs[-1]['passed']:
            b = Path(tempfile.mkdtemp(prefix='p0-', dir=BUILD)).resolve()
            runs.append(run_phase(b, 'fresh', fixtures))
        rebuilt = False
        rebuilt_inventory = {}
        if len(runs) == 3 and runs[-1]['passed']:
            restored = Path(tempfile.mkdtemp(prefix='p0-logical-restore-', dir=BUILD)).resolve()
            prepared = subprocess.run([str(checker), str(a), str(fixtures[0].server_port), 'rebuild', str(restored)],
                                      capture_output=True, timeout=15)
            rebuilt = prepared.returncode == 0
            for line in prepared.stdout.decode(errors='strict').splitlines():
                if line.startswith('RESTORE ') and '=' in line:
                    key, value = line[8:].split('=', 1)
                    if key in ('areas', 'empty_areas') and value.isdigit():
                        rebuilt_inventory[key] = int(value)
            if rebuilt:
                runs.append(run_phase(restored, 'local-restored', fixtures))
            else:
                print('P0 logical storage reconstruction failed:', prepared.stderr.decode(errors='replace')[:160])
        cookies_rebuilt = False
        cookie_bootstrap = {'passed': False}
        if len(runs) == 4 and runs[-1]['passed']:
            restored_cookies = Path(tempfile.mkdtemp(prefix='p0-cookie-restore-', dir=BUILD)).resolve()
            cookie_bootstrap = bootstrap_cookies(restored_cookies, fixtures[0].server_port)
            if cookie_bootstrap['passed']:
                prepared = subprocess.run([str(cookie_checker), str(a), 'rebuild', str(restored_cookies)], capture_output=True, timeout=15)
                cookies_rebuilt = prepared.returncode == 0
            if cookies_rebuilt:
                runs.append(run_phase(restored_cookies, 'cookie-restored', fixtures))
            elif cookie_bootstrap['passed']:
                print('P0 logical Cookie reconstruction failed:', prepared.stderr.decode(errors='replace')[:160])
        report = {'schema':1, 'probe_passed':len(runs) == 5 and rebuilt and cookies_rebuilt and all(r['passed'] for r in runs),
                  'indexeddb_synthetic_source': a.name,
                  'p0_gate_passed':False,
                  'logical_local_storage_rebuilt': rebuilt,
                  'logical_local_storage_inventory': rebuilt_inventory,
                  'logical_cookies_rebuilt': cookies_rebuilt,
                  'cookie_bootstrap': cookie_bootstrap,
                  'closed_local_storage_check_sha256': checker_sha256,
                  'closed_sqlite_check_sha256': sqlite_checker_sha256,
                  'closed_cookie_check_sha256': cookie_checker_sha256,
                  'logical_cookie_reader_verified': len(runs) == 5 and all(r['observations'].get('closed_cookie_logical_values') and
                      r['observations'].get('closed_cookie_no_login_projection') for r in runs),
                  'sqlite_posix_lock_proves_host_exit': False,
                  'executable_sha256':receipt['bundle']['Contents/MacOS/StarryFishP0']['sha256'],
                  'runs':runs}
        if (verify_bundle() != receipt or hashlib.sha256(checker.read_bytes()).hexdigest() != checker_sha256 or
                hashlib.sha256(sqlite_checker.read_bytes()).hexdigest() != sqlite_checker_sha256 or
                hashlib.sha256(cookie_checker.read_bytes()).hexdigest() != cookie_checker_sha256):
            raise ValueError('build changed during engine probe')
        (BUILD / 'p0-result.json').write_text(json.dumps(report, indent=2) + '\n')
        return 0 if report['probe_passed'] else 1
    finally:
        for server in fixtures:
            server.shutdown()
            server.server_close()
        certificate_dir.cleanup()
        # Retain synthetic state for diagnosis; do not recursively delete an unknown profile.


if __name__ == '__main__':
    raise SystemExit(main())
