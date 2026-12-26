"""Small trust-boundary regression checks; all data is synthetic."""
from pathlib import Path
import hashlib
import base64
import io
import json
import os
import plistlib
import re
import tempfile
import unittest
from unittest.mock import patch
import zipfile
import sys
import subprocess

HOST = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(HOST))
from build import APP, BUILD, CEF, checked, inspect_bytes, verify_extension_files, verify_bundle, user_script_members, SCRIPT_BUNDLES, ROOT, ASSET_HASHES, bundled_extensions, runtime_manifest
from build import EMBEDDED_SOURCES, desktop, plist, source_inputs
from user_script_package import PAGE_SCRIPTS, assemble


class BuildInputs(unittest.TestCase):
    def test_bundled_extensions_cannot_request_debugger_access(self):
        for role in ('Scripts', 'zeroomega'):
            for key in ('permissions', 'optional_permissions'):
                with self.assertRaisesRegex(ValueError, 'debugger'):
                    runtime_manifest(json.dumps({key: ['debugger']}), role)

    @unittest.skipUnless(APP.exists(), 'build the probe first')
    def test_bundled_extension_identity_preserves_upstream_manifest(self):
        identities = bundled_extensions()
        for value in identities.values():
            parsed = subprocess.run(['openssl', 'pkey', '-pubin', '-inform', 'DER', '-noout'], input=base64.b64decode(value['public_key']), capture_output=True, timeout=5)
            self.assertEqual(parsed.returncode, 0)
        self.assertNotEqual(identities['zeroomega']['id'], identities['Scripts']['id'])
        original = (HOST / '.deps/zeroomega/manifest.json').read_bytes()
        for name in ('StarryFish', 'StarryFishP0', 'StarryFishShellSmoke'):
            root = BUILD / (name + '.app') / 'Contents/Resources'
            self.assertEqual((root / 'UpstreamManifests/zeroomega.json').read_bytes(), original)
            runtime = json.loads((root / 'zeroomega/manifest.json').read_bytes())
            self.assertEqual(runtime.pop('key'), identities['zeroomega']['public_key'])
            self.assertEqual(runtime, json.loads(original))

    @unittest.skipUnless((BUILD / 'build-receipt.json').exists(), 'build the candidate first')
    def test_development_identity_and_private_material_isolation(self):
        receipt = json.loads((BUILD / 'build-receipt.json').read_text())
        signing = receipt['development_signing']
        self.assertFalse(signing['keychain_import'])
        self.assertFalse(signing['public_distribution'])
        self.assertEqual(signing['kind'], 'AD_HOC')
        self.assertFalse(signing['keychain_cross_build_authorization_verified'])
        for name in ('StarryFish.app', 'StarryFishP0.app', 'StarryFishShellSmoke.app'):
            app = BUILD / name
            subprocess.run(['codesign', '--verify', '--deep', '--strict', str(app)], check=True, capture_output=True)
            result = subprocess.run(['codesign', '-d', '--verbose=2', str(app)], check=True, capture_output=True, text=True)
            self.assertIn('Signature=adhoc', result.stderr)
        for key in ('bundle', 'candidate_bundle', 'smoke_bundle'):
            self.assertFalse(any(name.endswith(('.p12', '.pem', 'identity.json')) or '.local-signing' in name for name in receipt[key]))
        self.assertFalse(any('.local-signing' in name for name in receipt['source_inputs']))
        for name in ('login_resume_model.h', 'login_redirect_model.h', 'helper_window_model.h'):
            self.assertIn('app/src/' + name, receipt['source_inputs'])

    @unittest.skipUnless((BUILD / 'StarryFish.app').exists(), 'build the candidate first')
    def test_declared_minimum_covers_packaged_binaries(self):
        minimum = tuple(map(int, CEF['minimum_macos'].split('.')))
        def binary_minimum(path):
            result = subprocess.run(['/usr/bin/vtool', '-show-build', str(path)], check=True,
                                    capture_output=True, text=True, timeout=5)
            versions = re.findall(r'^\s+minos ([0-9.]+)$', result.stdout, re.MULTILINE)
            self.assertTrue(versions)
            return max(tuple(map(int, v.split('.'))) for v in versions)
        for name in ('StarryFish', 'StarryFishP0', 'StarryFishShellSmoke'):
            app = BUILD / (name + '.app')
            plists = [app / 'Contents/Info.plist', *app.glob('Contents/Frameworks/*.app/Contents/Info.plist')]
            self.assertGreater(len(plists), 1)
            for path in plists:
                info = plistlib.loads(path.read_bytes())
                self.assertEqual(info['LSMinimumSystemVersion'], CEF['minimum_macos'])
                self.assertLessEqual(binary_minimum(path.parent / 'MacOS' / info['CFBundleExecutable']), minimum)
            engine = app / 'Contents/Frameworks/Chromium Embedded Framework.framework/Chromium Embedded Framework'
            self.assertEqual(binary_minimum(engine), minimum)
            for library in (app / 'Contents/Frameworks').rglob('*.dylib'):
                self.assertLessEqual(binary_minimum(library), minimum)

    @unittest.skipUnless((BUILD / 'StarryFish.app').exists(), 'build the candidate first')
    def test_capture_cli_returns_before_browser_start(self):
        executable = BUILD / 'StarryFish.app/Contents/MacOS/StarryFish'
        requests = [
            {'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {'protocolVersion': '2025-06-18'}},
            {'jsonrpc': '2.0', 'id': 2, 'method': 'tools/list'},
            {'jsonrpc': '2.0', 'id': 3, 'method': 'tools/call', 'params': {'name': 'gbf_capture_start'}},
        ]
        result = subprocess.run([str(executable), '--capture-mcp', '--browser-pid', str(os.getpid())],
                                input=''.join(json.dumps(value) + '\n' for value in requests),
                                capture_output=True, text=True, timeout=5, check=True)
        replies = [json.loads(value) for value in result.stdout.splitlines()]
        self.assertEqual(len(replies), 3)
        self.assertEqual(result.stderr, '')
        self.assertEqual(replies[0]['result']['protocolVersion'], '2025-06-18')
        self.assertEqual(len(replies[1]['result']['tools']), 5)
        self.assertTrue(replies[2]['result']['isError'])
        self.assertEqual(json.loads(replies[2]['result']['content'][0]['text'])['error'],
                         'browser_capture_endpoint_unavailable')

    @unittest.skipUnless((BUILD / 'native/BackupChecks').exists(), 'build backup checks first')
    def test_backup_swift_bridge_keeps_supported_deployment_target(self):
        for name in ('BackupChecks', 'ClosedStorageChecks', 'ClosedLocalStorageChecks', 'ClosedProfileChecks', 'ClosedSqliteChecks', 'ClosedCookieChecks', 'ClosedIndexedDbChecks', 'CookieCryptoChecks', 'CookieKeyChecks', 'CookieKeyFixture', 'StarryFishCookieKey', 'leveldb/CMakeFiles/leveldb.dir/db/db_impl.cc.o', 'snappy/CMakeFiles/snappy.dir/snappy.cc.o'):
            executable = BUILD / 'native' / name
            result = subprocess.run(['/usr/bin/vtool', '-show-build', str(executable)], check=True,
                                    capture_output=True, text=True, timeout=5)
            versions = re.findall(r'^\s+minos ([0-9.]+)$', result.stdout, re.MULTILINE)
            self.assertTrue(versions)
            self.assertTrue(all(tuple(map(int, v.split('.'))) <= tuple(map(int, CEF['minimum_macos'].split('.'))) for v in versions))
        receipt = verify_bundle()
        self.assertIn('hosts/macos/src/backup_gcm.swift', receipt['source_inputs'])
        self.assertEqual(set(receipt['closed_storage_dependencies']), {'leveldb', 'snappy'})

    @unittest.skipUnless((BUILD / 'StarryFish.app').exists(), 'build the candidate first')
    def test_candidate_excludes_synthetic_features(self):
        candidate = (BUILD / 'StarryFish.app/Contents/MacOS/StarryFish').read_bytes()
        fixture = (BUILD / 'StarryFishShellSmoke.app/Contents/MacOS/StarryFishShellSmoke').read_bytes()
        for marker in (b'use-mock-keychain', b'Synthetic display fixture', b'SF_DISPLAY ', b'Downloads-fresh', b'helper-fixture', b'helper_install_prepared', b'Synthetic login fixture', b'Synthetic helper initialization failure', b'dual-fresh', b'Page.crash', b'helper_crash_cooldown_cleared', b'CLEANUP cache_drained=', b'StarryFish synthetic cleanup v1', b'cleanup-refuse', b'cleanup-interrupt', b'CLEANUP interrupted=', b'cleanup-retry-fixture', b'CLEANUP retry_candidate_bound=', b'cleanup-maintenance-fixture', b'CLEANUP source_trees_unchanged=', b'CLEANUP preparation_interrupted='):
            self.assertNotIn(marker, candidate)
            self.assertIn(marker, fixture)
        self.assertNotIn(b'StarryFish synthetic storage guard', candidate)
        self.assertIn(b'StarryFish synthetic storage guard', (APP / 'Contents/MacOS/StarryFishP0').read_bytes())
        self.assertNotIn(b'StarryFish synthetic IndexedDB', candidate)
        self.assertIn(b'StarryFish synthetic IndexedDB', (APP / 'Contents/MacOS/StarryFishP0').read_bytes())

    @unittest.skipUnless((BUILD / 'native/StarryFishCookieKey').exists(), 'build the isolated key worker first')
    def test_cookie_key_worker_has_no_fixture_backend(self):
        worker = (BUILD / 'native/StarryFishCookieKey').read_bytes()
        fixture = (BUILD / 'native/CookieKeyFixture').read_bytes()
        for marker in (b'synthetic-key', b'STARRYFISH_KEY_FIXTURE_SENTINEL', b'hang-after'):
            self.assertNotIn(marker, worker)
            self.assertIn(marker, fixture)
        self.assertIn(b'Chromium Safe Storage', worker)
        self.assertNotIn(b'Chromium Safe Storage', fixture)
        result = subprocess.run([str(BUILD / 'native/StarryFishCookieKey'), '--invalid'], capture_output=True, timeout=5)
        self.assertEqual((result.returncode, result.stdout, result.stderr), (2, b'', b''))

    @unittest.skipUnless(APP.exists(), 'build the probe first')
    def test_storage_guard_rejects_unmarked_and_unrelated_profiles(self):
        executable = APP / 'Contents/MacOS/StarryFishP0'
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            unrelated = root / 'unrelated'
            unrelated.write_text('synthetic unrelated data')
            for phase in ('guard-control', 'guard-fresh', 'guard-resume', 'local-restored', 'cookie-restored', 'cookie-bootstrap', 'indexed-seed', 'indexed-resume', 'indexed-copy', 'indexed-omega-copy', 'indexed-omega-restore', 'indexed-omega-verify', 'omega-component', 'omega-component-resume', 'guard-restored', 'guard-restored-resume'):
                result = subprocess.run([str(executable), str(root), '12345', phase], capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 2)
            (root / 'starryfish-p0-synthetic').write_bytes(b'StarryFish synthetic P0 mock-keychain v2\0')
            result = subprocess.run([str(executable), str(root), '12345', 'guard-resume'], capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(unrelated.read_text(), 'synthetic unrelated data')
            result = subprocess.run([str(executable), str(root), '12345', 'cookie-restored'], capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(unrelated.read_text(), 'synthetic unrelated data')
            result = subprocess.run([str(executable), str(root), '12345', 'local-restored'], capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(unrelated.read_text(), 'synthetic unrelated data')

    @unittest.skipUnless((BUILD / 'native/ClosedStorageChecks').exists(), 'build closed storage checks first')
    def test_zeroomega_storage_rebuild_rejects_unmarked_source(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            source, target = root / 'source', root / 'target'
            source.mkdir(mode=0o700)
            target.mkdir(mode=0o700)
            (source / 'unrelated').write_text('retain')
            for mode in ('omega-rebuild', 'omega-check'):
                result = subprocess.run([str(BUILD / 'native/ClosedStorageChecks'), str(source), mode, str(target)], capture_output=True, timeout=5)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(list(target.iterdir()), [])
                self.assertEqual((source / 'unrelated').read_text(), 'retain')

    @unittest.skipUnless((BUILD / 'StarryFishShellSmoke.app').exists(), 'build the shell first')
    def test_shell_rejects_unmarked_resume_and_nonempty_fresh(self):
        executable = BUILD / 'StarryFishShellSmoke.app/Contents/MacOS/StarryFishShellSmoke'
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            unrelated = root / 'unrelated'
            unrelated.write_text('synthetic unrelated data')
            for phase in ('fresh', 'resume', 'helpers-failed', 'helpers-restored', 'dual-fresh', 'dual-resume', 'dual-deferred', 'dual-error', 'cleanup', 'cleanup-refuse', 'cleanup-cancel', 'cleanup-stay', 'cleanup-other-stay', 'cleanup-recover', 'cleanup-ui-retry', 'cleanup-ui-retry-cancel', 'cleanup-ui-retry-stay', 'cleanup-prepare', 'cleanup-ui-abandon', 'cleanup-ui-abandon-cancel', 'cleanup-ui-abandon-stay'):
                result = subprocess.run([str(executable), str(root), '12345', phase, *([str(root)] if phase.startswith('helpers-') else [])], capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 2)
            marker = root / 'shell-synthetic'
            marker.symlink_to(unrelated)
            result = subprocess.run([str(executable), str(root), '12345', 'resume'], capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(unrelated.read_text(), 'synthetic unrelated data')
            helpers = root / 'helpers'
            helpers.mkdir(mode=0o700)
            result = subprocess.run([str(executable), str(helpers), '12345', 'helpers', str(root)], capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(list(helpers.iterdir()), [])

    @unittest.skipUnless((BUILD / 'StarryFishShellSmoke.app').exists(), 'build the shell first')
    def test_cleanup_fixture_requires_exact_fresh_parent(self):
        executable = BUILD / 'StarryFishShellSmoke.app/Contents/MacOS/StarryFishShellSmoke'
        with tempfile.TemporaryDirectory() as temporary:
            base = Path(temporary).resolve()
            root = base / 'application'
            root.mkdir(mode=0o700)
            for phase in ('cleanup', 'cleanup-refuse', 'cleanup-cancel', 'cleanup-stay', 'cleanup-other-stay', 'cleanup-recover', 'cleanup-ui-retry', 'cleanup-ui-retry-cancel', 'cleanup-ui-retry-stay', 'cleanup-prepare', 'cleanup-ui-abandon', 'cleanup-ui-abandon-cancel', 'cleanup-ui-abandon-stay'):
                result = subprocess.run([str(executable), str(root), '12345', phase], capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(list(root.iterdir()), [])
            (base / 'cleanup-fixture').write_text('StarryFish synthetic cleanup v1\n')
            (base / 'neighbor').write_text('synthetic neighbor\n')
            cache = base / 'cache'
            cache.mkdir(mode=0o700)
            (cache / 'foreign').write_text('retain')
            result = subprocess.run([str(executable), str(root), '12345', 'cleanup'], capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(list(root.iterdir()), [])
            self.assertEqual((cache / 'foreign').read_text(), 'retain')

    @unittest.skipUnless((BUILD / 'StarryFish.app').exists(), 'build the candidate first')
    def test_cleanup_child_rejects_unowned_requests_without_ui(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            for app, name in (('StarryFish.app', 'StarryFish'), ('StarryFishShellSmoke.app', 'StarryFishShellSmoke')):
                for command in ('--cleanup-child', '--cancel-cleanup-child'):
                    result = subprocess.run([str(BUILD / app / 'Contents/MacOS' / name), command, str(root)], capture_output=True, timeout=5)
                    self.assertEqual(result.returncode, 2)
                    self.assertEqual(list(root.iterdir()), [])

    def test_version_and_shared_input_inventory(self):
        inputs = source_inputs()
        for path, expected in desktop.shared_inputs().items():
            self.assertEqual(inputs[path], expected)
        for source in desktop.cef_files():
            name = source.relative_to(ROOT).as_posix()
            self.assertEqual(inputs[name], hashlib.sha256(source.read_bytes()).hexdigest(), name)
        self.assertIn('app/src/scripts/script_groups.json', inputs)
        for symbol, filename in PAGE_SCRIPTS.items():
            source = ROOT / 'app/src' / filename
            self.assertEqual(EMBEDDED_SOURCES[symbol], source)
            self.assertEqual(inputs['app/src/' + filename], hashlib.sha256(source.read_bytes()).hexdigest())
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'Contents').mkdir()
            plist(root, 'StarryFish', 'org.starryfish.test')
            info = plistlib.loads((root / 'Contents/Info.plist').read_bytes())
            self.assertEqual(info['CFBundleShortVersionString'], desktop.version())
            for ref, stamp in (('refs/heads/main', None), ('refs/tags/v0.1.14', None),
                               ('refs/tags/macos-preview-20261226', '20261226'),
                               ('refs/tags/macos-preview-20261226.02', '20261226.02'),
                               ('refs/tags/macos-preview-20261226.99', '20261226.99'),
                               ('refs/tags/macos-preview-20261226.01', None),
                               ('refs/tags/macos-preview-20261226.2', None),
                               ('refs/tags/macos-preview-20260229.02', None),
                               ('refs/tags/macos-preview-20261226-test', None)):
                with patch.dict(os.environ, {'GITHUB_REF': ref}):
                    plist(root, 'StarryFish', 'org.starryfish.test')
                    tagged = plistlib.loads((root / 'Contents/Info.plist').read_bytes())
                    self.assertEqual(tagged.get('StarryFishPreviewDate'), stamp)

    def test_static_registration_without_app_bundle(self):
        # Exercise the same script contract as Windows, with CEF's static manifest.
        members = user_script_members()
        members['manifest.json'] = runtime_manifest(members['manifest.json'], 'Scripts')
        with tempfile.TemporaryDirectory() as directory:
            for name, data in members.items():
                (Path(directory) / name).write_bytes(data)
            check = ROOT / 'hosts/webview2/checks/user_scripts.js'
            subprocess.run(['node', check, directory, '--static'], check=True, timeout=30)

    def test_fixed_user_script_assembly_rejects_changed_assets(self):
        raw = {name: (ROOT / 'app/src/bundled_assets' / name).read_bytes() for name in ASSET_HASHES}
        adapters = {p.name: p.read_bytes() for p in (ROOT / 'app/src/scripts').iterdir()}
        good = assemble(raw, adapters, static_registration=True)
        self.assertEqual(good, user_script_members())
        changed = dict(raw)
        changed['gbf-bookmark-0.2.8.user.js'] += b'\nchanged'
        with self.assertRaises(ValueError):
            assemble(changed, adapters, static_registration=True)
        missing = dict(adapters)
        del missing['isolated_bridge.js']
        with self.assertRaises(ValueError):
            assemble(raw, missing, static_registration=True)
        self.assertEqual(good['gbf-bookmark.js'], raw['gbf-bookmark-0.2.8.user.js'])
        self.assertEqual(good['gbf-translation.js'], raw['gbf-translation-2.9.5.user.js'])
        self.assertTrue(json.loads(good['manifest.json'])['content_scripts'])

    @unittest.skipUnless((BUILD / 'StarryFish.app').exists(), 'build the candidate first')
    def test_packaged_user_scripts_and_notices(self):
        for name in ('StarryFish', 'StarryFishShellSmoke'):
            root = BUILD / (name + '.app') / 'Contents/Resources'
            for folder, only in SCRIPT_BUNDLES.items():
                members = user_script_members(only)
                original_manifest = members['manifest.json']
                members['manifest.json'] = runtime_manifest(original_manifest, 'Scripts')
                self.assertEqual({p.name: p.read_bytes() for p in (root / folder).iterdir()}, members)
                self.assertEqual((root / 'UpstreamManifests' / (folder + '.json')).read_bytes(), original_manifest)
            for license in ('gbf-bookmark-MIT.txt', 'BLHXFY-MIT.txt'):
                self.assertEqual((root / 'Licenses' / license).read_bytes(), (ROOT / 'licenses' / license).read_bytes())
        self.assertFalse((APP / 'Contents/Resources/Scripts').exists())

    def test_hash_and_link_rejection(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'fixture'
            path.write_bytes(b'synthetic')
            digest = hashlib.sha256(b'synthetic').hexdigest()
            checked(path, digest)
            path.write_bytes(b'changed')
            with self.assertRaises(ValueError):
                checked(path, digest)
            link = Path(directory) / 'link'
            link.symlink_to(path)
            with self.assertRaises(ValueError):
                checked(link, hashlib.sha256(b'changed').hexdigest())

    def test_unknown_extracted_file_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'manifest.json').write_text('{}')
            verify_extension_files(root, {'manifest.json'})
            (root / 'unexpected').write_text('synthetic unrelated content')
            with self.assertRaises(ValueError):
                verify_extension_files(root, {'manifest.json'})

    def test_archive_traversal_rejected_by_shared_inspector(self):
        output = io.BytesIO()
        with zipfile.ZipFile(output, 'w') as archive:
            archive.writestr('../outside', b'synthetic')
        with self.assertRaises(ValueError):
            inspect_bytes(output.getvalue(), 'zeroomega')

    @unittest.skipUnless((APP / 'Contents/MacOS/StarryFishP0').exists(), 'build the native probe first')
    def test_native_profile_boundary(self):
        executable = APP / 'Contents/MacOS/StarryFishP0'
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            target = root / 'target'
            target.mkdir(mode=0o700)
            link = root / 'link'
            link.symlink_to(target, target_is_directory=True)
            def rejected(path, phase):
                result = subprocess.run([str(executable), str(path), '12345', phase],
                                        capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 2)
            rejected(link, 'fresh')
            target.chmod(0o755)
            rejected(target, 'fresh')
            target.chmod(0o700)
            unrelated = target / 'unrelated'
            unrelated.write_text('synthetic unrelated data')
            rejected(target, 'fresh')
            rejected(target, 'resume')
            marker = target / 'starryfish-p0-synthetic'
            marker.symlink_to(unrelated)
            rejected(target, 'resume')
            marker.unlink()
            marker.write_bytes(b'StarryFish synthetic P0 v1\x00')
            marker.chmod(0o600)
            rejected(target, 'resume')
            self.assertEqual(unrelated.read_text(), 'synthetic unrelated data')


if __name__ == '__main__':
    unittest.main()
