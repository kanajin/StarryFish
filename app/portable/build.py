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
    from user_script_package import ASSET_HASHES, PAGE_SCRIPTS
    src = root / 'app/src'
    yield from sorted((src / 'scripts').iterdir())
    for name in ASSET_HASHES:
        yield src / 'bundled_assets' / name
    for name in PAGE_SCRIPTS.values():
        yield src / name
    yield root / 'app/tools/user_script_package.py'
    yield root / 'app/tools/bookmark_config.py'


def compare(receipts, root=desktop.REPO):
    expected = desktop.identity(root)
    sources = desktop.shared_inputs(root)
    for host, (field, prefix) in INVENTORIES.items():
        receipt = receipts.get(host)
        if not isinstance(receipt, dict) or receipt.get('desktop') != expected:
            raise ValueError(host + ': missing or different desktop version or digest')
        files = receipt.get(field)
        if not isinstance(files, dict) or any(files.get(prefix + key) != value for key, value in sources.items()):
            raise ValueError(host + ': missing or different shared source in native inventory')
    for path in extension_files(root):
        name = path.relative_to(root).as_posix()
        win_name = name if name.startswith('app/tools/') else 'project/' + name
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        if receipts['windows']['inputs'].get(win_name) != digest:
            raise ValueError('windows: different script input ' + name)
        if receipts['macos']['source_inputs'].get(name) != digest:
            raise ValueError('macos: different script input ' + name)
    return expected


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
    commands.add_parser('test').add_argument('--expected', help='expected JSON from the identity command')
    check = commands.add_parser('compare', help='compare already verified host build receipts')
    for host in INVENTORIES:
        check.add_argument('--' + host, type=Path, required=True)
    args = parser.parse_args()
    if args.command == 'test':
        test(args.expected)
    elif args.command == 'compare':
        try:
            receipts = {host: json.loads(getattr(args, host).read_text(encoding='utf-8')) for host in INVENTORIES}
            print('PASS shared inputs only', json.dumps(compare(receipts), sort_keys=True))
        except (OSError, ValueError) as error:
            parser.error(str(error))
    else:
        print(json.dumps(desktop.identity(), sort_keys=True))
