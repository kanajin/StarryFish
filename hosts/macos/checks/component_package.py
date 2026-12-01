"""Independent ZIP writer and adversarial inputs for the native importer."""
from pathlib import Path
import hashlib
import io
import json
import os
import stat
import struct
import subprocess
import sys
import tempfile
import warnings
import zipfile

EXECUTABLE = Path(sys.argv[1]).resolve()


def members(role='tarou'):
    tarou = role == 'tarou'
    entry = 'src/views/sidePanel/main.html' if tarou else 'src/panel/index.html'
    manifest = {'manifest_version': 3, 'name': 'Tarou' if tarou else role, 'version': '1.2.3',
                'permissions': ['storage', 'tabs', 'scripting'], 'host_permissions': ['*://*.granbluefantasy.jp/*'],
                'background': {'service_worker': 'worker.js', 'type': 'module'},
                'content_scripts': [{'matches': ['*://*.granbluefantasy.jp/*'], 'js': ['content.js'],
                                     'run_at': 'document_end', 'world': 'ISOLATED'}]}
    return {'manifest.json': json.dumps(manifest).encode(), entry: b'<!doctype html><title>Synthetic helper</title>',
            'worker.js': b'// synthetic worker', 'content.js': b'// synthetic content'}


class Streaming(io.BytesIO):
    def seek(self, *args):
        raise io.UnsupportedOperation('synthetic streaming archive')


def archive(files, prefix='', method=zipfile.ZIP_DEFLATED, streaming=False):
    output = Streaming() if streaming else io.BytesIO()
    with warnings.catch_warnings():
        warnings.simplefilter('ignore', UserWarning)
        with zipfile.ZipFile(output, 'w', compression=method) as package:
            for name, data in files.items() if isinstance(files, dict) else files:
                if isinstance(name, zipfile.ZipInfo):
                    package.writestr(name, data)
                else:
                    package.writestr(prefix + name, data)
    return output.getvalue()


def main():
    os.umask(0o077)
    count = 0
    with tempfile.TemporaryDirectory(prefix='component-native-') as temporary:
        root = Path(temporary).resolve()

        def check(raw, accept=False, role='tarou', suffix='.zip'):
            nonlocal count
            path = root / (str(count) + suffix)
            path.write_bytes(raw)
            result = subprocess.run([str(EXECUTABLE), str(path), role], capture_output=True, text=True, timeout=5)
            assert result.returncode == (0 if accept else 1), (count, result.stdout, result.stderr)
            if accept:
                report = json.loads(result.stdout)
                assert report['archive_sha256'] == hashlib.sha256(raw).hexdigest()
                with zipfile.ZipFile(io.BytesIO(raw)) as package:
                    manifest = next(n for n in package.namelist() if n.endswith('manifest.json'))
                    prefix = manifest[:-len('manifest.json')]
                    tree = sorted((n[len(prefix):], hashlib.sha256(package.read(n)).hexdigest())
                                  for n in package.namelist() if not n.endswith('/'))
                expected = hashlib.sha256(json.dumps(tree, ensure_ascii=True, separators=(',', ':')).encode()).hexdigest()
                assert report['tree_sha256'] == expected and report['files'] == len(tree)
            else:
                assert result.stdout == 'REJECTED\n'
            count += 1
            return path

        for role in ('tarou', 'arcarum-dungeon'):
            for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                check(archive(members(role), method=method), True, role)
            check(archive(members(role), prefix='local-chosen-root/', streaming=True), True, role)
        check(archive(members()), True, suffix='.ZIP')

        good = members()
        for name in ('../outside', '/outside', './relative', 'AUX', 'x:y', 'x\\y', 'trail.', 'trail ', 'a//b', '/'.join(['deep'] * 17)):
            check(archive({**good, name: b'synthetic'}))
        for added in ({'File/a': b'x', 'file/b': b'y'}, {'x': b'x', 'x/a': b'y'}, {'Worker.js': b'changed'}):
            check(archive({**good, **added}))
        check(archive(list(good.items()) + [('worker.js', b'duplicate')]))
        link = zipfile.ZipInfo('linked')
        link.create_system = 3
        link.external_attr = (stat.S_IFLNK | 0o777) << 16
        check(archive([*good.items(), (link, b'../outside')]))
        check(archive({**good, 'bomb.txt': b'x' * (1024 * 1024)}))
        check(archive({**good, 'other/manifest.json': good['manifest.json']}))
        check(archive(good, prefix='extension/')[:-22])
        check(b'MZ' + archive(good))
        check(archive(good) + b'trailing')
        check(archive(good, method=zipfile.ZIP_BZIP2))
        root_files = {'extension/' + name: value for name, value in good.items()}
        check(archive({**root_files, 'outside.txt': b'x'}))

        raw = bytearray(archive(good, method=zipfile.ZIP_STORED))
        raw[30 + len('manifest.json')] ^= 1
        check(raw)
        raw = bytearray(archive(good))
        central = raw.index(b'PK\x01\x02')
        struct.pack_into('<I', raw, central + 20, 0xffffffff)
        check(raw)
        raw = bytearray(archive(good))
        central = raw.index(b'PK\x01\x02')
        struct.pack_into('<H', raw, 6, 0x10)
        struct.pack_into('<H', raw, central + 8, 0x10)
        check(raw)
        raw = bytearray(archive(good, streaming=True))
        descriptor = raw.index(b'PK\x07\x08')
        raw[descriptor + 4] ^= 1
        check(raw)

        def manifest(value):
            check(archive({**good, 'manifest.json': json.dumps(value).encode()}))

        original = json.loads(good['manifest.json'])
        for value in [3.0, True, 2]:
            manifest({**original, 'manifest_version': value})
        for value in ['0', '01.2', '65536', '1.2.3.4.5', '', '1..2']:
            manifest({**original, 'version': value})
        manifest({**original, 'name': 'arcarum-dungeon'})
        manifest({**original, 'permissions': ['storage', 'cookies']})
        manifest({**original, 'permissions': ['storage', 'storage']})
        manifest({**original, 'optional_host_permissions': ['<all_urls>']})
        manifest({**original, 'side_panel': {'default_path': 'worker.js'}})
        manifest({**original, 'background': {'service_worker': '../worker.js'}})
        manifest({**original, 'background': {'service_worker': 'missing.js'}})
        manifest({**original, 'background': {'service_worker': '%77orker.js'}})
        manifest({**original, 'content_scripts': [{'matches': ['<all_urls>'], 'js': ['content.js']}]})
        manifest({**original, 'content_scripts': [{'matches': ['*://*.granbluefantasy.jp/*'], 'js': ['content.js'], 'world': 'MAIN'}]})
        manifest({**original, 'content_scripts': [{'matches': ['*://*.granbluefantasy.jp/*'], 'js': ['content.js'], 'run_at': 'document_start'}]})
        manifest({**original, 'action': {'default_popup': 'missing.html'}})
        manifest({**original, 'icons': {'16': 'missing.png'}})
        manifest({**original, 'web_accessible_resources': [{'matches': ['<all_urls>'], 'resources': ['worker.js']}]})
        for raw_manifest in (b'{"name":"Tarou","name":"Tarou"}', b'{"name":"Tarou","na\\u006de":"Tarou"}',
                             b'{"manifest_version":3,"name":"Tarou",}', b'{"description":"\\ud800"}',
                             b'[' * 34 + b'0' + b']' * 34, b'{"name":"\xff"}'):
            check(archive({**good, 'manifest.json': raw_manifest}))
        check(archive({name: value for name, value in good.items() if name != 'src/views/sidePanel/main.html'}))

        path = check(archive(good), True)
        for kind in ('symbolic', 'hard'):
            link = root / (kind + '.zip')
            link.symlink_to(path) if kind == 'symbolic' else os.link(path, link)
            result = subprocess.run([str(EXECUTABLE), str(link), 'tarou'], capture_output=True, text=True, timeout=5)
            assert result.returncode == 1 and result.stdout == 'REJECTED\n'
            count += 1
            link.unlink()

        # Existing development snapshots add real compatibility evidence without
        # causing a CTest run to download code or depend on user files.
        deps = Path(__file__).resolve().parents[1] / '.deps'
        pinned = 0
        for role in ('tarou', 'arcarum-dungeon'):
            source = deps / (role + '.zip')
            if source.is_file() and not source.is_symlink():
                check(source.read_bytes(), True, role)
                pinned += 1
    print(f'PASS native helper package: {count} independent cases; {pinned} local development snapshots')


if __name__ == '__main__':
    main()
