"""Encrypted file boundary checks; private temporary files and a fixed test password only."""
from pathlib import Path
import fcntl
import os
import subprocess
import sys
import tempfile

executable = Path(sys.argv[1]).resolve(strict=True)
count = 0


def run(mode, path, data=b'', success=True):
    global count
    result = subprocess.run([str(executable), mode, str(path)], input=data, capture_output=True, timeout=12)
    assert (result.returncode == 0) == success, (mode, result.returncode)
    assert result.stderr == b''
    if not success:
        assert result.stdout == b'', 'failed reads must not release plaintext'
    count += 1
    return result.stdout


with tempfile.TemporaryDirectory(prefix='sf-backup-files-') as directory:
    root = Path(directory).resolve()
    payload = b'Synthetic backup only\x00\xff' * 31
    target = root / '资料备份.gbrbak'
    run('save-file', target, payload)
    packet = target.read_bytes()
    assert packet[:8] == b'GBRBAK01' and len(packet) == len(payload) + 68
    assert payload not in packet and target.stat().st_mode & 0o777 == 0o600
    assert run('open-file', target) == payload
    before = set(root.iterdir())
    run('save-file', target, b'different', False)
    assert target.read_bytes() == packet and set(root.iterdir()) == before
    for name, data in [('empty', b''), ('short', packet[:68]), ('truncated', packet[:-1]),
                       ('trailing', packet + b'x'), ('oversize', bytes(16 * 1024 * 1024 + 69))]:
        file = root / name
        file.write_bytes(data)
        run('open-file', file, success=False)
        assert file.read_bytes() == data
    altered = bytearray(packet)
    altered[-1] ^= 1
    (root / 'tampered').write_bytes(altered)
    run('open-file', root / 'tampered', success=False)
    for name, data in [('zero-save', b''), ('large-save', bytes(16 * 1024 * 1024 + 1))]:
        before = set(root.iterdir())
        run('save-file', root / name, data, False)
        assert set(root.iterdir()) == before
    for name, reference in [('link', target), ('dangling', root / 'missing')]:
        link = root / name
        link.symlink_to(reference)
        run('open-file', link, success=False)
        run('save-file', link, payload, False)
        assert link.is_symlink() and target.read_bytes() == packet
    hard = root / 'hard'
    os.link(target, hard)
    run('open-file', target, success=False)
    run('open-file', hard, success=False)
    hard.unlink()
    assert run('open-file', target) == payload
    folder = root / 'folder'
    folder.mkdir(mode=0o700)
    fifo = root / 'fifo'
    os.mkfifo(fifo, 0o600)
    for path in (folder, fifo):
        run('open-file', path, success=False)
        run('save-file', path, payload, False)
    alias = root / 'alias'
    alias.symlink_to(root, target_is_directory=True)
    run('open-file', alias / target.name, success=False)
    run('save-file', alias / 'new', payload, False)
    for path in (Path('relative.gbrbak'), root / 'folder' / '..' / 'new', root / 'bad\nname'):
        run('save-file', path, payload, False)
        run('open-file', path, success=False)
    folder.chmod(0o755)
    run('save-file', folder / 'public-parent', payload)
    assert run('open-file', folder / 'public-parent') == payload
    folder.chmod(0o777)
    run('save-file', folder / 'unsafe-parent', payload, False)
    run('open-file', folder / 'public-parent', success=False)
    folder.chmod(0o700)
    with target.open('rb') as held:
        fcntl.flock(held, fcntl.LOCK_EX | fcntl.LOCK_NB)
        run('open-file', target, success=False)
    maximum = root / 'maximum'
    maximum_payload = bytes([0xa7]) * (16 * 1024 * 1024)
    run('save-file', maximum, maximum_payload)
    assert run('open-file', maximum) == maximum_payload
    # Independent writers must never replace the winner, even after both preflights.
    race = root / 'race'
    writers = [subprocess.Popen([str(executable), 'save-file', str(race)], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE) for _ in range(2)]
    for writer in writers:
        writer.stdin.write(payload)
        writer.stdin.close()
        writer.stdin = None
    for writer in writers:
        out, error = writer.communicate(timeout=12)
        assert out == error == b''
    assert sorted(writer.returncode for writer in writers) == [0, 1]
    count += 1
    assert run('open-file', race) == payload
    for stage in root.glob('gbrowser-file-*.pending'):
        assert stage.stat().st_mode & 0o777 == 0o600
        assert run('open-file', stage) == payload
    assert target.read_bytes() == packet
print(f'PASS {count} encrypted local file operations; no real profile or keychain access')
