"""Common input identity for the desktop hosts. Reads repository sources only."""
from pathlib import Path
import hashlib
import json
import re

REPO = Path(__file__).resolve().parents[2]


def version(root=REPO):
    value = (root / 'VERSION').read_text(encoding='ascii').strip()
    if not re.fullmatch(r'(?:0|[1-9][0-9]{0,4})(?:\.(?:0|[1-9][0-9]{0,4})){2}', value) or any(
            int(field) > 65535 for field in value.split('.')):
        raise ValueError('Expected VERSION in MAJOR.MINOR.PATCH form, fields 0..65535')
    return value


def shared_files(root=REPO):
    """CMake and all build receipts use the same list of translation units."""
    portable = root / 'app/portable'
    paths = {root / 'VERSION', portable / 'sources.txt', portable / 'CMakeLists.txt',
             portable / 'desktop.py', portable / 'loading_script.h.in',
             root / 'app/src/loading_display.js', root / 'app/checks/desktop.cpp'}
    for name in (portable / 'sources.txt').read_text(encoding='ascii').splitlines():
        if not re.fullmatch(r'(app/src|hosts/common)/[a-z0-9_]+\.cpp', name):
            raise ValueError('Unexpected portable source path')
        paths.add(root / name)
    # Include headers conservatively, including the contract tests. Headers
    # are hashed here, not force-included in the native library.
    for name in ('app/src', 'app/checks', 'hosts/common'):
        paths.update((root / name).glob('*.h'))
    for path in sorted(paths, key=lambda p: p.relative_to(root).as_posix()):
        if path.is_symlink() or not path.is_file() or path.resolve() != path:
            raise ValueError('Missing or linked shared source: ' + path.name)
        yield path


def shared_inputs(root=REPO):
    return {p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in shared_files(root)}


def identity(root=REPO):
    data = json.dumps(shared_inputs(root), sort_keys=True, separators=(',', ':')).encode('ascii')
    return {'version': version(root), 'shared_sha256': hashlib.sha256(data).hexdigest()}
