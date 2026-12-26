"""Compile the shared library and run offline checks without any browser SDK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import unittest
import desktop

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(desktop.REPO / 'app/tools'))


def cmake_path():
    command = shutil.which('cmake')
    if command or sys.platform != 'win32':
        return command or 'cmake'
    finder = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    vs = subprocess.check_output([finder, '-latest', '-products', '*', '-requires',
                                  'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                                  '-property', 'installationPath'], text=True).strip()
    return Path(vs) / 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'


# Host receipts retain their native inventories and path conventions.
# Checking these entries as well as the summary catches stale or mixed inputs.
INVENTORIES = {'windows': ('inputs', 'project/'), 'linux': ('sources', 'desktop/'),
               'macos': ('source_inputs', '')}


def extension_files(root):
    # These are shared by exactly two hosts. Linux disables extensions and
    # must not claim to include a script simply to match a receipt.
    from user_script_package import PAGE_SCRIPTS
    common = set(desktop.shared_files(root))
    for name in PAGE_SCRIPTS.values():
        path = root / 'app/src' / name
        if path not in common:
            yield path


def compare(receipts, root=desktop.REPO):
    expected = desktop.identity(root)
    inventories = {}
    for host, (field, _) in INVENTORIES.items():
        receipt = receipts.get(host)
        if not isinstance(receipt, dict) or receipt.get('desktop') != expected:
            raise ValueError(host + ': missing or different desktop version or digest')
        inventories[host] = receipt.get(field)
    check_inventories(inventories, root)
    return expected


def check_inventories(inventories, root, *, include_linux=True):
    sources = desktop.shared_inputs(root)
    for host, (_, prefix) in INVENTORIES.items():
        if host == 'linux' and not include_linux:
            continue
        files = inventories.get(host)
        if not isinstance(files, dict) or any(files.get(prefix + key) != value for key, value in sources.items()):
            raise ValueError(host + ': missing or different shared source in native inventory')
    for path in extension_files(root):
        name = path.relative_to(root).as_posix()
        win_name = 'project/' + name
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        if inventories['windows'].get(win_name) != digest:
            raise ValueError('windows: different script input ' + name)
        if inventories['macos'].get(name) != digest:
            raise ValueError('macos: different script input ' + name)
    for path in desktop.cef_files(root):
        name = path.relative_to(root).as_posix()
        linux_name = 'shared/' + path.relative_to(root / 'hosts/common').as_posix()
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        if include_linux and inventories['linux'].get(linux_name) != digest:
            raise ValueError('linux: different CEF input ' + name)
        if inventories['macos'].get(name) != digest:
            raise ValueError('macos: different CEF input ' + name)


def audit_windows(receipt, *, include_linux=True):
    """Check the Windows receipt against source inventories, without fabricating native receipts."""
    import importlib.util
    if not isinstance(receipt, dict) or receipt.get('desktop') != desktop.identity():
        raise ValueError('windows: stale desktop version or digest')
    inventories = {'windows': receipt.get('inputs')}
    for host, function in (('linux', 'source_manifest'), ('macos', 'source_inputs')):
        if host == 'linux' and not include_linux:
            continue
        path = desktop.REPO / 'hosts' / host / 'build.py'
        spec = importlib.util.spec_from_file_location('starryfish_' + host, path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        inventories[host] = getattr(module, function)()
    check_inventories(inventories, desktop.REPO, include_linux=include_linux)


def test(expected):
    before = desktop.identity()
    if expected is not None and before != json.loads(expected):
        raise SystemExit('Desktop version or input digest differs from the reference checkout')
    cmake = Path(cmake_path())
    # Give alternate toolchains a fresh cache instead of silently reusing
    # CMake's first selected compiler.
    suffix = '-' + Path(os.environ['CXX']).name if os.environ.get('CXX') else ''
    out = HERE / '.build' / (sys.platform + suffix)
    options = [] if sys.platform == 'win32' else ['-DCMAKE_BUILD_TYPE=Release']
    subprocess.run([cmake, '-S', HERE, '-B', out, *options], check=True)
    subprocess.run([cmake, '--build', out, '--config', 'Release', '--parallel', '4'], check=True)
    ctest = cmake.with_name('ctest.exe' if sys.platform == 'win32' else 'ctest')
    subprocess.run([ctest, '--test-dir', out, '-C', 'Release', '--output-on-failure',
                    '--no-tests=error'], check=True)
    tests = unittest.defaultTestLoader.discover(str(HERE), pattern='test_*.py')
    if not tests.countTestCases():
        raise SystemExit('No portable input checks found')
    if not unittest.TextTestRunner(verbosity=2).run(tests).wasSuccessful():
        raise SystemExit(1)
    if before != desktop.identity():
        raise SystemExit('Shared sources changed during checks')
    print('PASS shared code only', json.dumps(before, sort_keys=True))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('identity')
    audit = commands.add_parser('audit', help='check a local Windows receipt against Linux and macOS sources')
    audit.add_argument('--windows', type=Path, required=True)
    audit.add_argument('--scope', choices=('all', 'windows-macos'), default='all',
                       help='windows-macos avoids loading the experimental Linux host')
    commands.add_parser('test').add_argument('--expected', help='expected JSON from the identity command')
    check = commands.add_parser('compare', help='compare already verified host build receipts')
    for host in INVENTORIES:
        check.add_argument('--' + host, type=Path, required=True)
    args = parser.parse_args()
    if args.command == 'test':
        test(args.expected)
    elif args.command == 'audit':
        try:
            include_linux = args.scope == 'all'
            audit_windows(json.loads(args.windows.read_text(encoding='utf-8')), include_linux=include_linux)
            targets = 'Linux and macOS' if include_linux else 'macOS'
            print('PASS Windows receipt vs ' + targets + ' source inputs only')
        except (OSError, ValueError) as error:
            parser.error(str(error))
    elif args.command == 'compare':
        try:
            receipts = {host: json.loads(getattr(args, host).read_text(encoding='utf-8')) for host in INVENTORIES}
            print('PASS shared inputs only', json.dumps(compare(receipts), sort_keys=True))
        except (OSError, ValueError) as error:
            parser.error(str(error))
    else:
        print(json.dumps(desktop.identity(), sort_keys=True))
