"""Read only the fixed package's synthetic P0 IndexedDB through inert copies."""
from http.server import ThreadingHTTPServer
from pathlib import Path
import hashlib
import json
import os
import re
import subprocess
import tempfile
import threading

from build import APP, BUILD, verify_bundle
from indexed_db_probe import Fixture, clone, fingerprint, run


def main():
    os.umask(0o077)
    receipt = verify_bundle()
    previous = json.loads((BUILD / 'p0-result.json').read_text())
    name = previous.get('indexeddb_synthetic_source')
    if (not previous['probe_passed'] or not isinstance(name, str) or not re.fullmatch(r'p0-[a-z0-9_]{8}', name) or
            previous['executable_sha256'] != receipt['bundle']['Contents/MacOS/StarryFishP0']['sha256'] or
            len(previous['runs']) != 5 or not all(r['passed'] and r['observations'].get('owned_session_exited') for r in previous['runs'])):
        raise ValueError('run the current synthetic P0 to verified session exit first')
    source = BUILD / name
    if source.joinpath('starryfish-p0-synthetic').read_bytes() != b'StarryFish synthetic P0 mock-keychain v2\0':
        raise ValueError('unmarked synthetic ZeroOmega source')
    checker = BUILD / 'native/ClosedIndexedDbChecks'
    checker_identity = {'bytes': checker.stat().st_size, 'sha256': hashlib.sha256(checker.read_bytes()).hexdigest()}
    storage_checker = BUILD / 'native/ClosedStorageChecks'
    storage_identity = {'bytes': storage_checker.stat().st_size, 'sha256': hashlib.sha256(storage_checker.read_bytes()).hexdigest()}
    before = fingerprint(source)
    base = Path(tempfile.mkdtemp(prefix='zeroomega-indexeddb-synthetic-', dir=BUILD)).resolve()
    first, second = base / 'copy', base / 'copy-independent'
    for root in (first, second):
        root.mkdir(mode=0o700)
    capture = clone(checker, source, first, second, 'omega-clone')
    server = ThreadingHTTPServer(('127.0.0.1', 0), Fixture)
    server.lock = threading.Lock()
    server.requests = []
    threading.Thread(target=server.serve_forever, daemon=True).start()
    runs = []
    restored = []
    no_overwrite = []
    component_storage = {'prepared': False, 'verified_after_component': False, 'existing_target_rejected': False, 'proxy_listener_owned': False}
    proxy_request_count = None
    try:
        if capture['passed']:
            runs.append(run(first, 'indexed-omega-copy', server))
            if runs[-1]['passed']:
                runs.append(run(second, 'indexed-omega-copy', server))
            if len(runs) == 2 and all(r['passed'] for r in runs):
                captured = first.joinpath('zeroomega-logical-image').read_bytes()
                if captured != second.joinpath('zeroomega-logical-image').read_bytes():
                    raise ValueError('independent logical images differ')
                seeded = subprocess.run(['node', str(Path(__file__).resolve().parent / 'checks/zeroomega_idb_fixture.js'),
                                         '--seed-sync', str(first / 'zeroomega-logical-image')],
                                        capture_output=True, check=True, timeout=5).stdout
                for label, image in (('restored', captured), ('restored-nonempty-sync', seeded)):
                    if not image or len(image) > 16 * 1024 * 1024:
                        raise ValueError('synthetic logical image budget')
                    target = base / label
                    target.mkdir(mode=0o700)
                    for leaf, data in (('starryfish-p0-synthetic', b'StarryFish synthetic IndexedDB mock-keychain v1\n'),
                                       ('source-extension-key', first.joinpath('source-extension-key').read_bytes()),
                                       ('indexeddb-logical-ready', b'StarryFish synthetic ZeroOmega logical image v1\n'),
                                       ('zeroomega-logical-image', image)):
                        with target.joinpath(leaf).open('xb') as out:
                            out.write(data)
                    absent = not target.joinpath('Default').exists()
                    runs.append(run(target, 'indexed-omega-restore', server))
                    if not runs[-1]['passed']:
                        break
                    runs.append(run(target, 'indexed-omega-verify', server))
                    expected = hashlib.sha256(image).hexdigest()
                    matched = all(r['passed'] and r['logical_hash'] == expected for r in runs[-2:])
                    restored.append({'fixture': label, 'initial_browser_directory_absent': absent,
                                     'logical_roundtrip': matched, 'nonempty_sync': label == 'restored-nonempty-sync'})
                    before_retry = fingerprint(target)
                    retry = subprocess.run([str(APP / 'Contents/MacOS/StarryFishP0'), str(target), str(server.server_port),
                                            'indexed-omega-restore'], capture_output=True, timeout=5)
                    no_overwrite.append(retry.returncode == 2 and not retry.stdout and before_retry == fingerprint(target))
                    if not matched or not no_overwrite[-1]:
                        break
                if len(runs) == 6 and all(r['passed'] for r in runs):
                    target = base / 'restored'
                    prepared = subprocess.run([str(storage_checker), str(source), 'omega-rebuild', str(target)], capture_output=True, timeout=20)
                    component_storage['prepared'] = prepared.returncode == 0 and b'RESTORE omega_storage_verified=1' in prepared.stdout and b'RESTORE source_unchanged=1' in prepared.stdout
                    if component_storage['prepared']:
                        proxy_server = None
                        try:
                            proxy_port = int(target.joinpath('expected-proxy-port').read_text())
                            if proxy_port == server.server_port:
                                proxy_server = server
                            else:
                                proxy_server = ThreadingHTTPServer(('127.0.0.1', proxy_port), Fixture)
                                proxy_server.lock = threading.Lock()
                                proxy_server.requests = []
                                threading.Thread(target=proxy_server.serve_forever, daemon=True).start()
                            component_storage['proxy_listener_owned'] = True
                        except OSError:
                            pass
                        if component_storage['proxy_listener_owned']:
                            try:
                                runs.append(run(target, 'omega-component', server))
                                if runs[-1]['passed']:
                                    runs.append(run(target, 'omega-component-resume', server))
                                if len(runs) == 8 and all(r['passed'] for r in runs[-2:]):
                                    checked = subprocess.run([str(storage_checker), str(source), 'omega-check', str(target)], capture_output=True, timeout=20)
                                    component_storage['verified_after_component'] = checked.returncode == 0 and b'RESTORE omega_storage_verified=1' in checked.stdout and b'RESTORE source_unchanged=1' in checked.stdout
                            finally:
                                with proxy_server.lock:
                                    proxy_request_count = len(proxy_server.requests)
                                if proxy_server is not server:
                                    proxy_server.shutdown()
                                    proxy_server.server_close()
                        before_retry = fingerprint(target)
                        retry = subprocess.run([str(storage_checker), str(source), 'omega-rebuild', str(target)], capture_output=True, timeout=20)
                        component_storage['existing_target_rejected'] = retry.returncode != 0 and before_retry == fingerprint(target)
    finally:
        server.shutdown()
        server.server_close()
    unchanged = before == fingerprint(source)
    if (verify_bundle() != receipt or checker.stat().st_size != checker_identity['bytes'] or
            hashlib.sha256(checker.read_bytes()).hexdigest() != checker_identity['sha256'] or
            storage_checker.stat().st_size != storage_identity['bytes'] or hashlib.sha256(storage_checker.read_bytes()).hexdigest() != storage_identity['sha256']):
        raise ValueError('build changed during ZeroOmega IndexedDB experiment')
    matched = len(runs) >= 2 and all(r['passed'] for r in runs[:2]) and runs[0]['logical_hash'] == runs[1]['logical_hash']
    rebuilt = len(runs) >= 6 and all(r['passed'] for r in runs[:6]) and len(restored) == 2 and all(r['initial_browser_directory_absent'] and r['logical_roundtrip'] for r in restored) and no_overwrite == [True, True]
    accepted = len(runs) == 8 and all(r['passed'] for r in runs[-2:]) and all(component_storage.values())
    passed = capture['passed'] and unchanged and matched and rebuilt and accepted
    report = {'schema': 3, 'synthetic_only': True, 'key_storage': 'mock-keychain-test-only',
              'experiment_passed': passed, 'source_unchanged': unchanged, 'logical_hashes_match': matched,
              'logical_reconstruction_verified': rebuilt, 'restored': restored, 'existing_target_rejected': no_overwrite,
              'component_restore_verified': accepted, 'component_storage': component_storage, 'extension_storage_executable': storage_identity,
              'controlled_proxy_request_count': proxy_request_count,
              'product_capture_or_restore': False, 'zeroomega_version': '3.5.2',
              'native_capture': capture, 'native_capture_executable': checker_identity,
              'executable': receipt['bundle']['Contents/MacOS/StarryFishP0'], 'runs': runs}
    (BUILD / 'zeroomega-indexeddb-result.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
