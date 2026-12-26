"""Exercise the real CEF shutdown/cleanup path with disposable marked fixtures."""
from pathlib import Path
from http.server import ThreadingHTTPServer
import json
import hashlib
import stat
import os
import signal
import sqlite3
import subprocess
import tempfile
import threading
import time

from build import BUILD, verify_bundle
from shell_smoke import Fixture

APP = BUILD / 'StarryFishShellSmoke.app/Contents/MacOS/StarryFishShellSmoke'


def retained_storage(root):
    profiles = list((root / 'Profiles').glob('p-*'))
    if len(profiles) != 1:
        return False
    browser = profiles[0] / 'Browser/Default'
    if not (browser / 'Local Storage/leveldb').is_dir():
        return False
    for cookies in browser.rglob('Cookies'):
        if not cookies.is_file() or cookies.is_symlink():
            continue
        with sqlite3.connect(cookies.as_uri() + '?mode=ro', uri=True) as database:
            if database.execute("SELECT count(*) FROM cookies WHERE host_key='127.0.0.1' AND name='cleanup_synthetic'").fetchone()[0] == 1:
                return True
    return False


def execute(root, port, phase):
    checker = BUILD / 'native/ClosedProfileChecks'
    if phase == 'cleanup-cancel' and not checker.is_file():
        raise ValueError('build the closed profile checker first')
    process = subprocess.Popen([str(APP), str(root), str(port), phase], stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, text=True, start_new_session=True)
    busy_rejected = False
    if phase == 'cleanup-cancel':
        deadline = time.monotonic() + 5
        while process.poll() is None and time.monotonic() < deadline:
            if (root / 'catalogue.lock').is_file():
                try:
                    checked = subprocess.run([str(checker), str(root), 'busy', str(process.pid)], capture_output=True, timeout=3)
                except subprocess.TimeoutExpired:
                    break
                if checked.returncode == 0:
                    busy_rejected = True
                    break
            time.sleep(0.02)
    timeout = False
    try:
        output, errors = process.communicate(timeout=40)
    except subprocess.TimeoutExpired:
        timeout = True
        os.killpg(process.pid, signal.SIGTERM)
        try:
            output, errors = process.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            output, errors = process.communicate(timeout=3)
    if phase == 'cleanup-cancel':
        output += 'CLEANUP catalogue_busy_rejected=' + str(int(busy_rejected)) + '\n'
    return process.returncode, timeout, output, errors


def parse_checks(output):
    checks = {}
    for line in output.splitlines():
        if line.startswith('CLEANUP ') and '=' in line:
            key, value = line[8:].split('=', 1)
            checks[key] = value if key == 'helper_exit' else checks.get(key, True) and value == '1'
    return checks


def snapshot(paths):
    result = {}
    for root in paths:
        for path in [root, *root.rglob('*')]:
            info = path.lstat()
            if not (stat.S_ISDIR(info.st_mode) or stat.S_ISREG(info.st_mode)):
                raise ValueError('unexpected synthetic request entry')
            digest = hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else None
            result[str(path)] = (info.st_dev, info.st_ino, info.st_uid, info.st_mode, info.st_nlink,
                                 info.st_size, info.st_mtime_ns, info.st_ctime_ns, digest)
    return result


def run(port, phase):
    with tempfile.TemporaryDirectory(prefix='cleanup-synthetic-', dir=BUILD) as temporary:
        base = Path(temporary).resolve()
        root = base / 'application'
        root.mkdir(mode=0o700)
        (base / 'cleanup-fixture').write_text('StarryFish synthetic cleanup v1\n')
        (base / 'neighbor').write_text('synthetic neighbor\n')
        started = time.monotonic()
        maintenance = phase.startswith('cleanup-ui-abandon')
        repeated = maintenance or phase.startswith('cleanup-ui-retry')
        producer_phase = 'cleanup-prepare' if maintenance else 'cleanup-recover' if repeated else phase
        returncode, timeout, output, errors = execute(root, port, producer_phase)
        checks = parse_checks(output)
        old_snapshot = None
        if repeated:
            requests = list(base.glob('StarryFish-cleanup-request-*'))
            journals = [path for path in base.glob('StarryFish-cleanup-*') if path.is_dir() and not path.name.startswith('StarryFish-cleanup-request-')]
            producer_ok = returncode == 0 and not timeout and all(checks.get(key) for key in ('storage', 'confirmation_default_cancel', 'cache_drained', 'browsers_closed', 'cef_shutdown', 'deferred', 'preparation_interrupted' if maintenance else 'interrupted')) and root.exists() == maintenance and (base / 'cache').exists() == maintenance and len(requests) == 1 and len(journals) == 2
            if maintenance:
                producer_ok = producer_ok and retained_storage(root) and len(list((base / 'cache').glob('*.sfc'))) == 8 and all(sorted(path.name for path in journal.iterdir()) == ['inventory', 'transaction-owner'] for journal in journals)
            if not producer_ok:
                raise ValueError('synthetic retry producer did not reach its interruption boundary')
            old_snapshot = snapshot([requests[0], *journals])
            if not maintenance:
                root.mkdir(mode=0o700)
            (base / 'cleanup-interrupt').unlink()
            (base / ('cleanup-maintenance-fixture' if maintenance else 'cleanup-retry-fixture')).write_text('StarryFish synthetic maintenance v1\n' if maintenance else 'StarryFish synthetic retry v1\n')
            existing_cache_rejected = None
            if phase == 'cleanup-ui-retry':
                cache = base / 'cache'
                cache.mkdir(mode=0o700)
                (cache / 'foreign').write_text('synthetic retained cache\n')
                refused, refused_timeout, _, _ = execute(root, port, phase)
                existing_cache_rejected = refused == 2 and not refused_timeout and not list(root.iterdir()) and (cache / 'foreign').read_text() == 'synthetic retained cache\n' and snapshot([requests[0], *journals]) == old_snapshot
                (cache / 'foreign').unlink()
                cache.rmdir()
            returncode, timeout, retry_output, retry_errors = execute(root, port, phase)
            checks = parse_checks(retry_output)
            checks['producer_interrupted'] = producer_ok
            if existing_cache_rejected is not None:
                checks['existing_cache_rejected'] = existing_cache_rejected
            output += retry_output
            errors += retry_errors
            checks['new_browser_storage_retained'] = retained_storage(root)
            checks['new_roots_retained'] = (root / 'owner').read_text() == 'StarryFish macOS profiles v1\n' and (base / 'cache/owner').read_text() == 'StarryFish macOS public static cache v1\n'
            checks['new_cache_retained'] = len(list((base / 'cache').glob('*.sfc'))) == 8
            if phase in ('cleanup-ui-retry', 'cleanup-ui-abandon'):
                checks['old_request_completed'] = checks.get('complete') is True and checks.get('helper_exit') == '0' and not requests[0].exists() and not any(path.exists() for path in journals)
            else:
                checks['old_request_unchanged'] = snapshot([requests[0], *journals]) == old_snapshot
                checks['wait_unchanged'] = not (requests[0] / 'wait.state').exists()
                checks['retry_not_scheduled'] = 'retry_wait_recorded' not in checks and 'helper_exit' not in checks and 'complete' not in checks
        if phase == 'cleanup-recover':
            requests = list(base.glob('StarryFish-cleanup-request-*'))
            checks['two_roots_isolated'] = not root.exists() and not (base / 'cache').exists()
            checks['old_cache_retained'] = sum(len(list(path.glob('data/*.sfc'))) for path in base.glob('StarryFish-cleanup-*') if path.is_dir() and not path.name.startswith('StarryFish-cleanup-request-')) == 8
            root.mkdir(mode=0o700)
            (base / 'cache').mkdir(mode=0o700)
            (root / 'new-data').write_text('new synthetic application data\n')
            (base / 'cache/new-data').write_text('new synthetic cache data\n')
            (base / 'cleanup-interrupt').unlink()
            retry = subprocess.run([str(APP), '--cleanup-child', str(requests[0])], capture_output=True, text=True, timeout=40)
            retry_checks = dict(line[8:].split('=', 1) for line in retry.stdout.splitlines() if line.startswith('CLEANUP ') and '=' in line)
            checks['retry_completed'] = retry.returncode == 0 and retry_checks.get('complete') == '1' and retry_checks.get('helper_exit') == '0'
            checks['new_data_retained'] = (root / 'new-data').read_text() == 'new synthetic application data\n' and (base / 'cache/new-data').read_text() == 'new synthetic cache data\n'
            checks['request_removed'] = len(requests) == 1 and not requests[0].exists()
        required = {'storage', 'cache_drained', 'browsers_closed', 'cef_shutdown'}
        if not repeated:
            required.add('confirmation_default_cancel')
        checks['neighbor_retained'] = (base / 'neighbor').read_text() == 'synthetic neighbor\n'
        checks['marker_retained'] = (base / 'cleanup-fixture').read_text() == 'StarryFish synthetic cleanup v1\n'
        checks['no_journal_left'] = not [p for p in base.glob('StarryFish-cleanup-*') if not p.name.startswith('StarryFish-cleanup-request-')]
        required |= {'neighbor_retained', 'marker_retained'}
        if phase not in ('cleanup-ui-retry-cancel', 'cleanup-ui-retry-stay', 'cleanup-ui-abandon-cancel', 'cleanup-ui-abandon-stay'):
            required.add('no_journal_left')
        if phase == 'cleanup':
            checks['roots_removed'] = not root.exists() and not (base / 'cache').exists()
            required |= {'complete', 'started', 'roots_removed', 'deferred'}
            checks['child_succeeded'] = checks.get('helper_exit') == '0'
            required.add('child_succeeded')
        elif repeated:
            required |= {'producer_interrupted', 'retry_candidate_bound', 'retry_default_cancel', 'retry_scope_label', 'new_browser_storage', 'new_browser_storage_retained', 'new_roots_retained', 'new_cache_retained'}
            if maintenance:
                required.add('metadata_only_label')
            if phase in ('cleanup-ui-retry', 'cleanup-ui-abandon'):
                required |= {'retry_wait_recorded', 'old_request_completed', 'complete', 'started', 'source_trees_unchanged' if maintenance else 'new_trees_unchanged'}
                if not maintenance:
                    required.add('existing_cache_rejected')
            else:
                required |= {'old_request_unchanged', 'wait_unchanged', 'retry_not_scheduled'}
                if phase.endswith('-cancel'):
                    required.add('retry_cancelled')
                else:
                    required |= {'retry_intent_armed', 'beforeunload_cancelled', 'cleanup_intent_cancelled', 'cleanup_after_stay', 'controller_retained', 'proxy_menu_restored', 'proxy_not_replayed', 'cache_worker_alive', 'main_retained'}
        elif phase == 'cleanup-recover':
            required |= {'interrupted', 'deferred', 'two_roots_isolated', 'old_cache_retained', 'retry_completed', 'new_data_retained', 'request_removed'}
        else:
            checks['roots_retained'] = (root / 'owner').read_text() == 'StarryFish macOS profiles v1\n' and (base / 'cache/owner').read_text() == 'StarryFish macOS public static cache v1\n'
            checks['storage_retained'] = retained_storage(root)
            checks['cache_retained'] = len(list((base / 'cache').glob('*.sfc'))) == 8
            required |= {'roots_retained', 'storage_retained', 'cache_retained'}
            if phase == 'cleanup-refuse':
                checks['refusal_before_delete'] = checks.get('complete') is False and checks.get('started') is False and checks.get('helper_exit') == '2'
                requests = list(base.glob('StarryFish-cleanup-request-*'))
                checks['request_retained'] = len(requests) == 1 and requests[0].stat().st_mode & 0o777 == 0o700 and (requests[0] / 'request').stat().st_mode & 0o777 == 0o600
                required.add('request_retained')
                checks['foreign_retained'] = (root / 'foreign-note').read_text() == 'synthetic retained file\n'
                required |= {'refusal_before_delete', 'foreign_retained'}
            else:
                checks['cleanup_not_requested'] = 'complete' not in checks and 'started' not in checks
                required |= {'cleanup_not_requested'}
                required |= {'confirmation_cancelled'} if phase == 'cleanup-cancel' else {'beforeunload_cancelled', 'cleanup_intent_cancelled', 'cleanup_after_stay', 'controller_retained', 'proxy_menu_restored', 'proxy_not_replayed', 'cache_worker_alive', 'main_retained'}
                if phase == 'cleanup-other-stay':
                    required.add('other_page_resumed')
                if phase == 'cleanup-cancel':
                    try:
                        checked = subprocess.run([str(BUILD / 'native/ClosedProfileChecks'), str(root), 'closed'], capture_output=True, timeout=15)
                    except subprocess.TimeoutExpired:
                        checked = None
                    checks['closed_cohort_read'] = checked is not None and checked.returncode == 0
                    required |= {'catalogue_busy_rejected', 'closed_cohort_read'}
                    if checked is not None and checked.returncode:
                        errors += 'StarryFish: closed cohort check failed: ' + checked.stderr.decode(errors='replace')[:240]
        passed = not timeout and returncode == 0 and all(checks.get(key) for key in required)
        if not passed:
            for line in (output + errors).splitlines():
                if line.startswith(('CLEANUP ', 'SHELL diagnostic_', 'StarryFish:')):
                    print(line[:240])
        return {'phase': phase, 'passed': passed, 'returncode': returncode, 'timeout': timeout,
                'elapsed_seconds': round(time.monotonic() - started, 2), 'checks': checks}


def main():
    os.umask(0o077)
    receipt = verify_bundle()
    checker = BUILD / 'native/ClosedProfileChecks'
    checker_sha256 = hashlib.sha256(checker.read_bytes()).hexdigest()
    server = ThreadingHTTPServer(('127.0.0.1', 0), Fixture)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    phases = []
    try:
        for phase in ('cleanup', 'cleanup-refuse', 'cleanup-cancel', 'cleanup-stay', 'cleanup-other-stay', 'cleanup-recover', 'cleanup-ui-retry', 'cleanup-ui-retry-cancel', 'cleanup-ui-retry-stay', 'cleanup-ui-abandon', 'cleanup-ui-abandon-cancel', 'cleanup-ui-abandon-stay'):
            phases.append(run(server.server_port, phase))
            if not phases[-1]['passed']:
                break
    finally:
        server.shutdown()
        server.server_close()
    if verify_bundle() != receipt or hashlib.sha256(checker.read_bytes()).hexdigest() != checker_sha256:
        raise ValueError('build changed during cleanup probe')
    result = {'schema': 1, 'synthetic_only': True, 'key_storage': 'mock-keychain-test-only',
              'passed': len(phases) == 12 and all(phase['passed'] for phase in phases), 'phases': phases,
              'executable': receipt['smoke_bundle']['Contents/MacOS/StarryFishShellSmoke']}
    result['closed_profile_check_sha256'] = checker_sha256
    (BUILD / 'cleanup-result.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
