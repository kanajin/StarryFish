"""Offline checks. Never read an installed application or a user profile."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest

import build
import desktop

from user_script_package import ASSET_HASHES, PAGE_SCRIPTS, assemble


class DesktopInputs(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        for source in desktop.shared_files():
            path = self.root / source.relative_to(desktop.REPO)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(source.read_bytes())

    def test_single_version(self):
        path = self.root / 'VERSION'
        for value in ('v1.2.3', '00.1.2', '1.2', '1.2.3+dev', '1.2.65536', '1.2.3\n0.1.0'):
            path.write_text(value, encoding='ascii')
            with self.assertRaises(ValueError):
                desktop.identity(self.root)
        path.write_bytes(b'1.0.65535\r\n')
        self.assertEqual(desktop.identity(self.root)['version'], '1.0.65535')

    def test_source_list_cannot_escape(self):
        path = self.root / 'app/portable/sources.txt'
        for value in ('../outside.cpp', 'hosts/webview2/src/main.cpp', '/app/src/gbf_policy.cpp', 'app/src/missing.cpp'):
            path.write_text(value, encoding='ascii')
            with self.assertRaises(ValueError):
                desktop.identity(self.root)

    def test_digest_is_path_independent_and_detects_changes(self):
        before = desktop.identity()
        self.assertEqual(before, desktop.identity(self.root))
        for filename in ('VERSION', 'app/src/loading_display.js', 'app/portable/loading_script.h.in',
                         'app/src/scripts/script_groups.json', 'app/src/game_ui.js',
                         'app/src/gbf_policy.cpp', 'app/src/game_navigation.h', 'hosts/common/browser_policy.cpp',
                         'app/checks/desktop.cpp'):
            path = self.root / filename
            data = path.read_bytes()
            path.write_bytes(data + b'\n')
            self.assertNotEqual(desktop.identity(self.root)['shared_sha256'], before['shared_sha256'])
            path.write_bytes(data)

    def test_compare_requires_every_platform_and_native_inventory(self):
        identity = desktop.identity(self.root)
        hashes = desktop.shared_inputs(self.root)
        inputs = {
            'windows': {'inputs': {'project/' + key: value for key, value in hashes.items()}},
            'linux': {'sources': {'desktop/' + key: value for key, value in hashes.items()}},
            'macos': {'source_inputs': dict(hashes)},
        }
        for source in build.extension_files(desktop.REPO):
            name = source.relative_to(desktop.REPO).as_posix()
            target = self.root / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(source.read_bytes())
            digest = hashlib.sha256(source.read_bytes()).hexdigest()
            inputs['macos']['source_inputs'][name] = digest
            inputs['windows']['inputs']['project/' + name] = digest
        for source in desktop.cef_files():
            name = source.relative_to(desktop.REPO).as_posix()
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(source.read_bytes())
            digest = hashlib.sha256(source.read_bytes()).hexdigest()
            inputs['macos']['source_inputs'][name] = digest
            inputs['linux']['sources']['shared/' + name.removeprefix('hosts/common/')] = digest
        for entry in inputs.values():
            entry['desktop'] = identity.copy()
        self.assertEqual(build.compare(inputs, self.root), identity)
        pair = {'windows': inputs['windows']['inputs'], 'macos': dict(inputs['macos']['source_inputs'])}
        build.check_inventories(pair, self.root, include_linux=False)
        with self.assertRaisesRegex(ValueError, 'linux'):
            build.check_inventories(pair, self.root)
        for filename in ('hosts/common/cef/login_client.cpp', 'app/src/proxy_bridge.js',
                         'app/src/character_shortcuts.js'):
            stale = {**pair, 'macos': {**pair['macos'], filename: '0' * 64}}
            with self.assertRaisesRegex(ValueError, 'macos'):
                build.check_inventories(stale, self.root, include_linux=False)
        for host, field, key in (('linux', 'sources', 'shared/cef/login_client.cpp'),
                                 ('macos', 'source_inputs', 'hosts/common/posix/capture_transport.cpp')):
            original = inputs[host][field].pop(key)
            with self.assertRaisesRegex(ValueError, host):
                build.compare(inputs, self.root)
            inputs[host][field][key] = original
        for host, entry in inputs.items():
            for bad in (None, {'desktop': identity}, {**entry, 'desktop': {**identity, 'version': '9.9.9'}},
                        {**entry, 'desktop': {**identity, 'shared_sha256': '0' * 64}}):
                with self.assertRaisesRegex(ValueError, host):
                    build.compare({**inputs, host: bad}, self.root)
        with self.assertRaisesRegex(ValueError, 'macos'):
            inputs['macos']['source_inputs'].pop('app/src/scripts/script_groups.json')
            build.compare(inputs, self.root)
        inputs['windows']['inputs']['project/app/src/loading_display.js'] = '1' * 64
        with self.assertRaisesRegex(ValueError, 'windows'):
            build.compare(inputs, self.root)


class ExtensionInputs(unittest.TestCase):
    def setUp(self):
        src = desktop.REPO / 'app/src'
        self.raw = {name: (src / 'bundled_assets' / name).read_bytes() for name in ASSET_HASHES}
        self.adapters = {path.name: path.read_bytes() for path in (src / 'scripts').iterdir()}

    def test_shared_page_sources_exist(self):
        for filename in PAGE_SCRIPTS.values():
            self.assertTrue((desktop.REPO / 'app/src' / filename).is_file())

    def test_registration_only_changes_manifest(self):
        dynamic = assemble(self.raw, self.adapters)
        static = assemble(self.raw, self.adapters, static_registration=True)
        win = json.loads(dynamic.pop('manifest.json'))
        mac = json.loads(static.pop('manifest.json'))
        self.assertEqual(dynamic, static)
        self.assertNotIn('content_scripts', win)
        self.assertTrue({'scripting', 'storage'} <= set(win['permissions']))
        self.assertEqual(mac['permissions'], ['declarativeNetRequestWithHostAccess'])
        groups = json.loads(dynamic['script_groups.json'])
        self.assertCountEqual([(g['world'], g['runAt'], g['js']) for group in groups.values() for g in group],
                              [(g['world'], g['run_at'], g['js']) for g in mac['content_scripts']])
        for group in mac['content_scripts']:
            self.assertEqual(group['matches'], ['https://game.granbluefantasy.jp/*', 'https://gbf.game.mbga.jp/*'])

    def test_static_feature_selection(self):
        complete = assemble(self.raw, self.adapters, static_registration=True)
        groups = json.loads(complete['script_groups.json'])
        for feature in groups:
            files = assemble(self.raw, self.adapters, static_registration=True, only=feature)
            manifest = json.loads(files.pop('manifest.json'))
            self.assertCountEqual([group['js'] for group in groups[feature]],
                                  [group['js'] for group in manifest['content_scripts']])
            required = {name for group in groups[feature] for name in group['js']}
            if feature == 'translation':
                required.update({'worker.js', 'script_settings.js', 'request_policy.js'})
                self.assertEqual(manifest['permissions'], ['declarativeNetRequestWithHostAccess'])
            else:
                self.assertTrue({'background', 'host_permissions', 'permissions'}.isdisjoint(manifest))
            self.assertEqual(files, {name: complete[name] for name in required})
        with self.assertRaises(ValueError):
            assemble(self.raw, self.adapters, static_registration=True, only='any')
        with self.assertRaises(ValueError):
            assemble(self.raw, self.adapters, only='bookmarks')

    def test_invalid_content_cannot_enter_either_host(self):
        groups = json.loads(self.adapters['script_groups.json'])
        groups['translation'][0]['id'] = groups['bookmarks'][0]['id']
        for static in (False, True):
            for override in ({'script_groups.json': json.dumps(groups).encode()}, {'../escape': b''}):
                with self.assertRaises(ValueError):
                    assemble(self.raw, {**self.adapters, **override}, static_registration=static)
            with self.assertRaises(ValueError):
                assemble(self.raw, {k: v for k, v in self.adapters.items() if k != 'isolated_bridge.js'},
                         static_registration=static)
            with self.assertRaises(ValueError):
                assemble({**self.raw, 'GBF-Bookmark-Config.json': b'{}'}, self.adapters, static_registration=static)
