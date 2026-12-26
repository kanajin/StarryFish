"""Measure whether CEF request interception prevents extension startup writes.

This is a capability experiment, not a backup adapter or a passing isolation gate.
Only generated fixtures, private temporary profiles and mock keychain are used.
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
import hashlib
import os
import signal
import subprocess
import tempfile
import threading

from build import BUILD, verify_bundle
from checks.process_lifecycle import wait_owned_session_exit


class Fixture(BaseHTTPRequestHandler):
    def do_GET(self):
        with self.server.observation_lock:
            self.server.requests[self.path] = self.server.requests.get(self.path, 0) + 1
        if self.path == '/worker':
            self.server.worker_ready.set()
        self.send_response(200)
        self.send_header('Content-Length', '0')
        self.end_headers()

    def log_message(self, *_):
        pass


def source_identity(root):
    files = {}
    for path in (root / 'Default/Local Extension Settings').rglob('*'):
        info = path.lstat()
        if path.is_file() and not path.is_symlink():
            files[str(path.relative_to(root))] = (info.st_dev, info.st_ino, info.st_uid, info.st_mode, info.st_nlink,
                                                info.st_size, info.st_mtime_ns, info.st_ctime_ns, hashlib.sha256(path.read_bytes()).hexdigest())
    return files


def run(root, server, phase):
    with server.observation_lock:
        server.requests = {}
    server.worker_ready.clear()
    executable = BUILD / 'StarryFishP0.app/Contents/MacOS/StarryFishP0'
    process = subprocess.Popen([str(executable), str(root), str(server.server_port), phase],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, start_new_session=True)
    timeout = False
    live_rejected = None
    checker = BUILD / 'native/ClosedStorageChecks'
    if phase == 'guard-control':
        ready = server.worker_ready.wait(timeout=5)
        if ready and process.poll() is None:
            try:
                check = subprocess.run([str(checker), str(root), 'busy', str(process.pid)], capture_output=True, timeout=5)
                live_rejected = check.returncode == 0
            except subprocess.TimeoutExpired:
                live_rejected = False
        else:
            live_rejected = False
    try:
        output, _ = process.communicate(timeout=20)
    except subprocess.TimeoutExpired:
        timeout = True
        os.killpg(process.pid, signal.SIGTERM)
        try:
            output, _ = process.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            output, _ = process.communicate(timeout=3)
    observations = {}
    for line in output.splitlines():
        if line.startswith('GUARD ') and '=' in line:
            key, value = line[6:].split('=', 1)
            if key in ('read', 'worker_starts', 'page_starts', 'context_seen', 'context_blocked') and value.isdigit():
                observations[key] = int(value)
    with server.observation_lock:
        requests = dict(server.requests)
    session = wait_owned_session_exit(process.pid)
    observed = not timeout and process.returncode == 0 and session['verified'] and len(observations) == 5 and observations['read'] == 1
    closed, unchanged, api_nul_key_truncated = False, False, False
    if observed:
        before = source_identity(root)
        try:
            check = subprocess.run([str(checker), str(root), str(observations['worker_starts']), str(observations['page_starts']), 'fixture'],
                                   capture_output=True, timeout=10)
            closed = check.returncode == 0
            api_nul_key_truncated = b'OBS api_nul_key_truncated=1' in check.stdout
            if not closed:
                print('GUARD closed reader check failed:', check.stderr.decode(errors='replace')[:160])
        except subprocess.TimeoutExpired:
            closed = False
        unchanged = bool(before) and before == source_identity(root)
    else:
        before = {}
    return {'phase': phase, 'observed': observed, 'returncode': process.returncode, 'timeout': timeout, 'session_exit': session,
            'observations': observations, 'loopback_requests': requests, 'live_reader_rejected': live_rejected,
            'closed_storage_read': closed, 'source_files_unchanged': unchanged,
            'api_nul_key_truncated': api_nul_key_truncated,
            'table_files': sum(name.endswith(('.ldb', '.sst')) for name in before)}


def main():
    os.umask(0o077)
    receipt = verify_bundle()
    checker = BUILD / 'native/ClosedStorageChecks'
    checker_hash = hashlib.sha256(checker.read_bytes()).hexdigest()
    server = ThreadingHTTPServer(('127.0.0.1', 0), Fixture)
    server.observation_lock = threading.Lock()
    server.requests = {}
    server.worker_ready = threading.Event()
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        with tempfile.TemporaryDirectory(prefix='storage-guard-synthetic-', dir=BUILD) as temporary:
            root = Path(temporary).resolve()
            control, fresh = root / 'control', root / 'fresh'
            control.mkdir(mode=0o700)
            fresh.mkdir(mode=0o700)
            runs = [run(control, server, 'guard-control'), run(control, server, 'guard-resume'), run(fresh, server, 'guard-fresh')]
            restored = root / 'restored'
            restored.mkdir(mode=0o700)
            before = source_identity(control)
            prepared = subprocess.run([str(checker), str(control), 'rebuild', str(restored)], capture_output=True, timeout=20)
            rebuilt = prepared.returncode == 0 and b'RESTORE identity_rebound=1' in prepared.stdout
            if rebuilt:
                runs.append(run(restored, server, 'guard-restored'))
                if runs[-1]['observed'] and runs[-1]['closed_storage_read']:
                    runs.append(run(restored, server, 'guard-restored-resume'))
            else:
                print('GUARD logical reconstruction failed:', prepared.stderr.decode(errors='replace')[:160])
            source_unchanged = bool(before) and before == source_identity(control)
    finally:
        server.shutdown()
        server.server_close()
    if verify_bundle() != receipt or hashlib.sha256(checker.read_bytes()).hexdigest() != checker_hash:
        raise ValueError('build changed during storage guard experiment')
    baseline = runs[0]
    valid = all(r['observed'] for r in runs[:3]) and baseline['observations']['worker_starts'] == 1 and baseline['observations']['page_starts'] == 1
    valid = valid and baseline['loopback_requests'].get('/worker') == 1 and baseline['loopback_requests'].get('/page') == 1
    isolated = valid and all(r['observations']['worker_starts'] == prior and r['observations']['page_starts'] == prior and not r['loopback_requests']
                             for r, prior in zip(runs[1:3], (1, 0)))
    closed = all(r['closed_storage_read'] and r['source_files_unchanged'] for r in runs) and baseline['live_reader_rejected'] and any(r['table_files'] for r in runs)
    restored = rebuilt and source_unchanged and len(runs) == 5 and all(r['observed'] and r['closed_storage_read'] and r['source_files_unchanged'] and r['observations']['worker_starts'] == worker and r['observations']['page_starts'] == page and r['loopback_requests'].get('/worker') == 1 and r['loopback_requests'].get('/page') == 1 for r, worker, page in zip(runs[3:], (3, 4), (2, 3)))
    report = {'schema': 3, 'synthetic_only': True, 'key_storage': 'mock-keychain-test-only',
              'experiment_observed': valid, 'request_guard_isolates_storage': isolated,
              'closed_storage_reads_verified': closed, 'closed_storage_check_sha256': checker_hash,
              'logical_extension_restore_verified': restored, 'restore_source_unchanged': source_unchanged,
              'runs': runs, 'executable': receipt['bundle']['Contents/MacOS/StarryFishP0']}
    (BUILD / 'storage-guard-result.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps(report, indent=2))
    return 0 if valid and closed and restored else 1


if __name__ == '__main__':
    raise SystemExit(main())
