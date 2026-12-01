"""Native component transaction checks, including process death after fsync."""
from pathlib import Path
import hashlib
import json
import os
import select
import subprocess
import sys
import tempfile
from component_package import archive, members

EXECUTABLE = Path(sys.argv[1]).resolve()


def main():
    os.umask(0o077)
    with tempfile.TemporaryDirectory(prefix='component-transaction-') as temporary:
        work = Path(temporary).resolve()
        sources = {}
        for version in ('1.2.3', '2.0.0'):
            for role in ('tarou', 'arcarum-dungeon'):
                files = members(role)
                manifest = json.loads(files['manifest.json'])
                manifest['version'] = version
                files['manifest.json'] = json.dumps(manifest).encode()
                path = work / (role + '-' + version + '.zip')
                path.write_bytes(archive(files))
                sources[version, role] = path
        count = 0

        def run(root, command, *args, code=0):
            nonlocal count
            result = subprocess.run([str(EXECUTABLE), str(root), command, *map(str, args)],
                                    capture_output=True, text=True, timeout=10)
            assert result.returncode == code, (command, result.stdout, result.stderr, result.returncode)
            count += 1
            return result.stdout

        def prepare(root, version, *args, code=0):
            return run(root, 'prepare', sources[version, 'tarou'], sources[version, 'arcarum-dungeon'], *args, code=code)

        def verify(root, version):
            assert run(root, 'inspect') == 'CURRENT SETTLED\n'
            current = root / 'Components/Current'
            for role in ('tarou', 'arcarum-dungeon'):
                assert json.loads((current / role / 'manifest.json').read_text())['version'] == version
                assert (current / (role + '.zip')).read_bytes() == sources[version, role].read_bytes()
            assert all(not p.is_symlink() and p.stat().st_mode & 0o777 == (0o700 if p.is_dir() else 0o600)
                       for p in (root / 'Components').rglob('*'))

        for updating, provenance in ((False, False), (True, False), (False, True), (True, True)):
            for checkpoint in (1, 2, 3, 4):
                root = work / (('update' if updating else 'initial') + ('-source' if provenance else '')) / str(checkpoint)
                root.mkdir(parents=True, mode=0o700)
                if updating:
                    prepare(root, '1.2.3');run(root, 'apply');verify(root, '1.2.3')
                version = '2.0.0' if updating else '1.2.3'
                def prepare_next(*args, code=0):
                    return run(root, 'prepare-source' if provenance else 'prepare', sources[version, 'tarou'], sources[version, 'arcarum-dungeon'], *args, code=code)
                if checkpoint == 1:
                    prepare_next(checkpoint, code=73)
                else:
                    prepare_next();run(root, 'apply', checkpoint, code=73)
                run(root, 'apply');verify(root, version);run(root, 'apply');verify(root, version)
                if provenance:
                    current = root / 'Components/Current'
                    source = (current / 'source.json').read_bytes()
                    assert source == b'{"synthetic":"public-source"}\n'
                    assert (current / 'generation.state').read_text().splitlines()[-1] == hashlib.sha256(source).hexdigest()
                if updating:
                    old = list((root / 'Components').glob('stage-*/tarou/manifest.json'))
                    assert len(old) == 1 and json.loads(old[0].read_text())['version'] == '1.2.3'
                assert run(root, 'previous') == ('1.2.3 1.2.3\n' if updating else 'NONE\n')

        for provenance in (False, True):
            for checkpoint in (1, 2, 3, 4):
                root = work / f'restore-{provenance}-{checkpoint}';root.mkdir(mode=0o700)
                run(root, 'prepare-source' if provenance else 'prepare', sources['1.2.3', 'tarou'], sources['1.2.3', 'arcarum-dungeon'])
                run(root, 'apply');prepare(root, '2.0.0');run(root, 'apply')
                if checkpoint == 1:
                    run(root, 'restore', checkpoint, code=73)
                else:
                    run(root, 'restore');run(root, 'apply', checkpoint, code=73)
                run(root, 'apply');verify(root, '1.2.3');run(root, 'apply');verify(root, '1.2.3')
                assert run(root, 'previous') == '2.0.0 2.0.0\n'
                current = root / 'Components/Current'
                assert (current / 'source.json').exists() == provenance
                if provenance:
                    assert (current / 'source.json').read_bytes() == b'{"synthetic":"public-source"}\n'
                # Restoring keeps the failed/newer generation available too.
                assert any(json.loads(p.read_text())['version'] == '2.0.0' for p in (root / 'Components').glob('stage-*/tarou/manifest.json'))

        root = work / 'negative';root.mkdir(mode=0o700)
        prepare(root, '1.2.3');run(root, 'apply');verify(root, '1.2.3')
        run(root, 'restore', code=1)
        before = (root / 'Components/selection.state').read_bytes()
        corrupt = work / 'corrupt.zip';corrupt.write_bytes(b'not a ZIP')
        run(root, 'prepare', sources['2.0.0', 'tarou'], corrupt, code=1)
        assert (root / 'Components/selection.state').read_bytes() == before
        verify(root, '1.2.3')
        prepare(root, '2.0.0')
        pending = (root / 'Components/pending.state').read_bytes()
        run(root, 'restore', code=1)
        prepare(root, '2.0.0', code=1)
        assert (root / 'Components/pending.state').read_bytes() == pending
        run(root, 'apply');verify(root, '2.0.0')
        previous = root / 'Components/previous.state';previous_bytes = previous.read_bytes()
        def snapshot():
            return {str(p.relative_to(root)): p.read_bytes() for p in root.rglob('*') if p.is_file()}
        # A missing legacy receipt is unavailable; never guess by scanning stages.
        previous.unlink()
        assert run(root, 'previous') == 'NONE\n';run(root, 'restore', code=1)
        previous.write_bytes(previous_bytes)
        for broken in (b'unknown\n', previous_bytes.replace(b'SF-MAC-HELPER-PENDING-1', b'SF-MAC-HELPER-PENDING-2'),
                       previous_bytes.replace(previous_bytes.splitlines()[1], b'0' * 64),
                       previous_bytes.replace(previous_bytes.splitlines()[3], b'f' * 32),
                       previous_bytes[:-1] + b'0\n'):
            previous.write_bytes(broken);before_restore = snapshot()
            run(root, 'restore', code=1);assert snapshot() == before_restore
        previous.write_bytes(previous_bytes)
        retained = next((root / 'Components').glob('stage-*/tarou.zip'))
        retained_bytes = retained.read_bytes();retained.write_bytes(b'corrupted retained archive')
        before_restore = snapshot();run(root, 'restore', code=1);assert snapshot() == before_restore
        retained.write_bytes(retained_bytes)
        retained.unlink();outside_archive = work / 'outside-retained.zip';outside_archive.write_bytes(retained_bytes)
        retained.symlink_to(outside_archive);run(root, 'restore', code=1)
        assert outside_archive.read_bytes() == retained_bytes
        retained.unlink();retained.write_bytes(retained_bytes)
        assert run(root, 'previous') == '1.2.3 1.2.3\n'

        held = subprocess.Popen([str(EXECUTABLE), str(root), 'hold'], stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            assert select.select([held.stdout], [], [], 5)[0] and held.stdout.readline() == 'READY\n'
            run(root, 'inspect', code=1)
        finally:
            held.communicate('\n', timeout=5)
        assert held.returncode == 0

        original = root / 'Components/Current/tarou/worker.js'
        saved = original.read_bytes()
        original.write_bytes(b'modified')
        run(root, 'inspect', code=1)
        prepare(root, '1.2.3', code=1)
        original.write_bytes(saved)
        verify(root, '2.0.0')
        original.unlink()
        outside = work / 'unrelated';outside.write_bytes(saved)
        original.symlink_to(outside)
        run(root, 'inspect', code=1)
        assert outside.read_bytes() == saved
        original.unlink();original.write_bytes(saved)
        verify(root, '2.0.0')
        # The old generation remains addressable after the exchange; immutable
        # source paths presented to Chromium are Current/<role> on both versions.
        assert (root / 'Components/Current/tarou').relative_to(root).as_posix() == 'Components/Current/tarou'
        unknown = work / 'unknown';unknown.mkdir(mode=0o700)
        components = unknown / 'Components';components.mkdir(mode=0o700)
        unrelated = components / 'unrelated';unrelated.write_text('synthetic preserved file')
        run(unknown, 'inspect', code=1)
        assert unrelated.read_text() == 'synthetic preserved file'
    print(f'PASS native helper store: {count} process operations; initial/update interruption recovery and preserved originals')


if __name__ == '__main__':
    main()
