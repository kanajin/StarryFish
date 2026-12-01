"""Synthetic bounded native image/engine-read experiment; not a backup adapter."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import hashlib
import json
import os
import signal
import stat
import subprocess
import tempfile
import threading
import time

from build import APP, BUILD, verify_bundle
from checks.process_lifecycle import wait_owned_session_exit

class Fixture(BaseHTTPRequestHandler):
    def parse_request(self):
        valid = super().parse_request()
        if valid:
            with self.server.lock:
                self.server.requests.append(self.path)
        return valid

    def do_GET(self):
        self.send_response(200)
        self.send_header('Content-Length', '0')
        self.end_headers()

    def log_message(self, *_):
        pass


def fingerprint(root):
    rows = {}
    total = 0
    for path in [root, *root.rglob('*')]:
        info = path.lstat()
        if path.is_symlink() or info.st_uid != os.getuid() or info.st_mode & 0o077:
            raise ValueError('invalid synthetic source boundary')
        if stat.S_ISREG(info.st_mode):
            if info.st_nlink != 1 or info.st_size > 16 * 1024 * 1024:
                raise ValueError('invalid synthetic file')
            total += info.st_size
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
        elif stat.S_ISDIR(info.st_mode):
            digest = None
        else:
            raise ValueError('unexpected synthetic entry')
        if total > 64 * 1024 * 1024 or len(rows) >= 10000:
            raise ValueError('synthetic image exceeds budget')
        rows[str(path.relative_to(root))] = (info.st_dev, info.st_ino, info.st_uid, info.st_mode, info.st_nlink,
                                             info.st_size, info.st_mtime_ns, info.st_ctime_ns, digest)
    return rows


def run(root, phase, server):
    with server.lock:
        server.requests = []
    started = time.monotonic()
    process = subprocess.Popen([str(APP / 'Contents/MacOS/StarryFishP0'), str(root), str(server.server_port), phase],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, start_new_session=True)
    timed_out = False
    try:
        stdout, stderr = process.communicate(timeout=25)
    except subprocess.TimeoutExpired:
        timed_out = True
        os.killpg(process.pid, signal.SIGTERM)
        try:
            stdout, stderr = process.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            stdout, stderr = process.communicate(timeout=3)
    observations = {}
    logical_hash = None
    for line in stdout.splitlines():
        if line.startswith('IDB ') and '=' in line:
            key, value = line[4:].split('=', 1)
            if key == 'omega_hash':
                logical_hash = value
            elif value.isdigit():
                observations[key] = int(value)
    with server.lock:
        requests = list(server.requests)
    component = phase in ('omega-component', 'omega-component-resume')
    omega = phase.startswith('indexed-omega-') or component
    clone = (phase == 'indexed-copy' or omega) and not component
    session = wait_owned_session_exit(process.pid)
    required = ('foreign_frame_rejected', 'handles_released', 'check', 'primary_closed', 'loop_ended')
    required += (('component_version', 'component_storage', 'component_configuration', 'component_state', 'component_applied', 'component_directRestored') if component else
                 ('names', 'schema', 'rows', 'values', 'omega_state' if omega else 'blob'))
    passed = (not timed_out and process.returncode == 0 and session['verified'] and 'P0 shutdown_clean=1' in stdout.splitlines() and
              all(observations.get(key) == 1 for key in required) and observations.get('browser_count') == 0 and (omega or observations.get('starts') == (1 if phase == 'indexed-seed' else 2)) and
              requests == ([] if clone or component else ['/seed-ready']))
    if omega and not component:
        passed = (passed and isinstance(logical_hash, str) and len(logical_hash) == 64 and
                  all(c in '0123456789abcdef' for c in logical_hash) and observations.get('omega_image_verified') == 1)
        if phase == 'indexed-omega-restore':
            passed = (passed and observations.get('omega_logical_rebuilt') == 1 and
                      root.joinpath('indexeddb-logical-restored').read_bytes() == b'StarryFish synthetic ZeroOmega logical restored v1\n')
    if clone:
        extension = root / 'IndexedExtension'
        manifest = json.loads((extension / 'manifest.json').read_text())
        passed = passed and {p.name for p in extension.iterdir()} == {'manifest.json', 'probe.html'} and 'background' not in manifest
    (BUILD / 'indexeddb-probe-stderr.txt').write_text(stderr)
    (BUILD / 'indexeddb-probe-stdout.txt').write_text(stdout)
    report = {'phase': phase, 'passed': passed, 'returncode': process.returncode, 'timed_out': timed_out,
              'session_exit': session,
              'initialized': 'P0 initialized=1' in stdout.splitlines(), 'shutdown_clean': 'P0 shutdown_clean=1' in stdout.splitlines(),
              'elapsed_seconds': round(time.monotonic() - started, 2), 'observations': observations,
              'loopback_requests': requests, 'original_worker_absent': clone}
    if component:
        report['original_component_used'] = True
    if omega and not component:
        report['logical_hash'] = logical_hash
        image = root / 'zeroomega-logical-image'
        if image.is_file():
            report['logical_file_matches'] = hashlib.sha256(image.read_bytes()).hexdigest() == logical_hash
        else:
            report['logical_file_matches'] = False
        report['passed'] = passed and report['logical_file_matches']
    print(json.dumps(report, indent=2), flush=True)
    return report


def clone(checker, source, first, second, mode='clone'):
    result = subprocess.run([str(checker), str(source), mode, str(first), str(second)],
                            capture_output=True, text=True, timeout=20)
    observations = {}
    for line in result.stdout.splitlines():
        if line.startswith('CAPTURE ') and '=' in line:
            key, value = line[8:].split('=', 1)
            if value.isdigit():
                observations[key] = int(value)
    passed = result.returncode == 0 and all(observations.get(key) == 1 for key in
                ('original_lock_retained', 'blob_inventory_verified', 'source_unchanged'))
    if passed:
        for destination in (first, second):
            fingerprint(destination)
    (BUILD / 'indexeddb-capture-stderr.txt').write_text(result.stderr)
    report = {'passed': passed, 'returncode': result.returncode, 'observations': observations}
    print(json.dumps(report, indent=2), flush=True)
    return report


def main():
    os.umask(0o077)
    receipt = verify_bundle()
    checker = BUILD / 'native/ClosedIndexedDbChecks'
    checker_identity = {'bytes': checker.stat().st_size, 'sha256': hashlib.sha256(checker.read_bytes()).hexdigest()}
    server = ThreadingHTTPServer(('127.0.0.1', 0), Fixture)
    server.lock = threading.Lock()
    server.requests = []
    threading.Thread(target=server.serve_forever, daemon=True).start()
    runs = []
    unchanged = detached = False
    capture = {'passed': False}
    try:
        # Retain only these synthetic images for diagnosis, never real profiles.
        base = Path(tempfile.mkdtemp(prefix='indexeddb-synthetic-', dir=BUILD)).resolve()
        source, first, second = (base / name for name in ('source', 'copy', 'copy-detached'))
        for root in (source, first, second):
            root.mkdir(mode=0o700)
        runs.append(run(source, 'indexed-seed', server))
        if runs[-1]['passed']:
            runs.append(run(source, 'indexed-resume', server))
        if len(runs) == 2 and runs[-1]['passed']:
            before = fingerprint(source)
            capture = clone(checker, source, first, second)
            if capture['passed']:
                runs.append(run(first, 'indexed-copy', server))
                unchanged = before == fingerprint(source)
                if runs[-1]['passed'] and unchanged:
                    source.rename(base / 'source-detached')
                    detached = not source.exists()
                    runs.append(run(second, 'indexed-copy', server))
    finally:
        server.shutdown()
        server.server_close()
    if (verify_bundle() != receipt or checker.stat().st_size != checker_identity['bytes'] or
            hashlib.sha256(checker.read_bytes()).hexdigest() != checker_identity['sha256']):
        raise ValueError('build changed during IndexedDB experiment')
    passed = capture['passed'] and len(runs) == 4 and all(run['passed'] for run in runs) and unchanged and detached
    report = {'schema': 2, 'synthetic_only': True, 'key_storage': 'mock-keychain-test-only',
              'native_capture': capture, 'native_capture_executable': checker_identity,
              'experiment_passed': passed, 'source_unchanged_before_detach': unchanged,
              'original_path_absent_during_second_copy': detached, 'product_capture_or_restore': False,
              'executable': receipt['bundle']['Contents/MacOS/StarryFishP0'], 'runs': runs}
    (BUILD / 'indexeddb-probe-result.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
