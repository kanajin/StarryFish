"""Restore actual dual browser views across isolated process restarts."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
import os
import signal
import subprocess
import tempfile
import threading
import time

from build import BUILD, verify_bundle

APP = BUILD / 'StarryFishShellSmoke.app/Contents/MacOS/StarryFishShellSmoke'
EXPECTED = {'saved_mode', 'one_restored_view', 'layout', 'context', 'primary_storage', 'shared_profile'}


class Fixture(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path not in ('/home', '/home/ordinary', '/home/recovered', '/favicon.ico'):
            self.send_error(404)
            return
        if self.path == '/home':
            # A committed URL is visible before its document is ready.
            time.sleep(0.4)
        body = b'<!doctype html><meta charset="utf-8"><title>Synthetic dual restore</title><p>Local fixture</p>'
        self.send_response(503 if self.server.phase == 'dual-error' and self.path == '/home' else 200)
        self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def log_message(self, *_):
        pass


def run(root, server, phase):
    server.phase = phase
    started = time.monotonic()
    process = subprocess.Popen([str(APP), str(root), str(server.server_port), phase],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, start_new_session=True)
    timeout = False
    try:
        output, _ = process.communicate(timeout=35)
    except subprocess.TimeoutExpired:
        timeout = True
        os.killpg(process.pid, signal.SIGTERM)
        try:
            output, _ = process.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            output, _ = process.communicate(timeout=3)
    checks = {}
    for line in output.splitlines():
        if line.startswith('DUAL ') and '=' in line:
            key, value = line[5:].split('=', 1)
            if key in EXPECTED | {'deferred', 'ready', 'left_edge_expand'}:
                checks[key] = checks.get(key, True) and value == '1'
    panes = root / 'panes.state'
    try:
        fields = panes.read_text().split()
        checks['saved_enabled'] = (not panes.is_symlink() and panes.stat().st_mode & 0o777 == 0o600 and
                                   len(fields) == 3 and fields[:2] == ['SF-MAC-PANES-1', '1'] and 160 <= int(fields[2]) <= 10000)
    except (OSError, ValueError):
        checks['saved_enabled'] = False
    required = EXPECTED | {'saved_enabled'} | ({'deferred'} if phase in ('dual-deferred', 'dual-error') else set())
    if phase == 'dual-fresh':
        required.add('left_edge_expand')
    return {'phase': phase, 'passed': process.returncode == 0 and not timeout and all(checks.get(k) for k in required),
            'returncode': process.returncode, 'timeout': timeout, 'elapsed_seconds': round(time.monotonic()-started, 2), 'checks': checks}


def main():
    os.umask(0o077)
    receipt = verify_bundle()
    server = ThreadingHTTPServer(('127.0.0.1', 0), Fixture)
    server.phase = ''
    threading.Thread(target=server.serve_forever, daemon=True).start()
    phases, rejected = [], False
    try:
        with tempfile.TemporaryDirectory(prefix='dual-synthetic-', dir=BUILD) as temporary:
            root = Path(temporary).resolve()
            state = root / 'state'
            state.mkdir(mode=0o700)
            saved = None
            for phase in ('dual-fresh', 'dual-resume', 'dual-deferred', 'dual-error'):
                result = run(state, server, phase)
                if result['passed']:
                    current = (state / 'panes.state').read_bytes()
                    result['checks']['saved_width_retained'] = saved is None or current == saved
                    saved = current
                    result['passed'] = result['passed'] and result['checks']['saved_width_retained']
                phases.append(result)
                if not result['passed']:
                    break
            if len(phases) == 4 and all(p['passed'] for p in phases):
                isolated = root / 'independent'
                isolated.mkdir(mode=0o700)
                result = run(isolated, server, 'dual-fresh')
                result['phase'] = 'dual-isolated'
                phases.append(result)
                broken = b'SF-MAC-PANES-1\n2 500\n'
                (state / 'panes.state').write_bytes(broken)
                result = run(state, server, 'dual-resume')
                rejected = result['returncode'] == 2 and not result['timeout'] and (state / 'panes.state').read_bytes() == broken
    finally:
        server.shutdown()
        server.server_close()
    if verify_bundle() != receipt:
        raise ValueError('build changed during dual restore probe')
    report = {'schema': 1, 'synthetic_only': True, 'key_storage': 'mock-keychain-test-only',
              'passed': len(phases) == 5 and all(p['passed'] for p in phases) and rejected,
              'phases': phases, 'invalid_state_preserved': rejected,
              'executable': receipt['smoke_bundle']['Contents/MacOS/StarryFishShellSmoke']}
    (BUILD / 'dual-result.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps(report, indent=2))
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
