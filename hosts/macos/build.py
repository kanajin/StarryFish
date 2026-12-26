"""Build arm64 development bundles and separate synthetic test executables."""
from pathlib import Path
import argparse
import base64
import datetime
import hashlib
import io
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile

HOST = Path(__file__).resolve().parent
ROOT = HOST.parents[1]
DEPS = HOST / '.deps'
BUILD = HOST / '.build'
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'app/tools'))
from fetch_dependencies import LOCK
from component_package import inspect_bytes
from user_script_package import ASSET_HASHES, PAGE_SCRIPTS, assemble
sys.path.insert(0, str(ROOT / 'app/portable'))
import desktop
SOURCE_URL = 'https://codeload.github.com/zero-peak/ZeroOmega/zip/c367db220e2a3af1c65e5afffa4cf42c949f2908'
SOURCE_SHA = 'f49f1e64f20aeec59056accb774a0b61afd6bdcae7760e47472be78ae748f553'
DEPENDENCIES = json.loads((HOST / 'dependencies.json').read_text())
CEF = DEPENDENCIES['cef']
SDK = DEPS / CEF['archive'].removesuffix('.tar.bz2')
APP = BUILD / 'StarryFishP0.app'
APP_ICON = HOST / 'resources/StarryFish.icns'


def bundled_extensions():
    record = json.loads((HOST / 'bundled_extensions.json').read_text())
    if record.get('schema') != 1 or record.get('kind') != 'PUBLIC_EXTENSION_NAMESPACE_ONLY' or set(record['extensions']) != {'zeroomega', 'Scripts'}:
        raise ValueError('unknown bundled extension identities')
    for value in record['extensions'].values():
        raw = base64.b64decode(value['public_key'], validate=True)
        digest = hashlib.sha256(raw).hexdigest()[:32]
        expected = ''.join(chr(ord('a') + int(c, 16)) for c in digest)
        if len(raw) != 294 or value['id'] != expected:
            raise ValueError('bundled extension public namespace differs')
    return record['extensions']


def runtime_manifest(original, role):
    manifest = json.loads(original)
    # Only the separately validated Tarou helper may use the debugger API.
    if any('debugger' in manifest.get(field, []) for field in ('permissions', 'optional_permissions')):
        raise ValueError('bundled extension requests debugger access')
    if 'key' in manifest:
        raise ValueError('unexpected upstream identity key')
    manifest['key'] = bundled_extensions()[role]['public_key']
    return (json.dumps(manifest, ensure_ascii=False, separators=(',', ':')) + '\n').encode()


def checked(path, digest):
    if path.is_symlink() or not path.is_file():
        raise ValueError('regular dependency required')
    with path.open('rb') as stream:
        if hashlib.file_digest(stream, 'sha256').hexdigest() != digest:
            raise ValueError('dependency SHA256 differs: ' + path.name)


def fetch(url, target, digest, limit=64*1024*1024):
    if target.exists():
        checked(target, digest)
        return
    with tempfile.NamedTemporaryFile(prefix=target.name + '-', dir=DEPS, delete=False) as out:
        part = Path(out.name)
        try:
            with urllib.request.urlopen(url, timeout=60) as response:
                if not response.url.startswith('https://'):
                    raise ValueError('HTTPS required')
                count = 0
                while chunk := response.read(1024*1024):
                    count += len(chunk)
                    if count > limit:
                        raise ValueError('download budget exceeded')
                    out.write(chunk)
            out.flush()
            checked(part, digest)
            if target.exists() or target.is_symlink():
                raise ValueError('dependency appeared during download')
            os.link(part, target)
        finally:
            if part.exists():
                part.unlink()


def verify_extension_files(extension, expected):
    actual = {p.relative_to(extension).as_posix() for p in extension.rglob('*') if p.is_file() or p.is_symlink()}
    if actual != expected:
        raise ValueError('extension contains unexpected or missing files')


def prepare(download=False):
    DEPS.mkdir(exist_ok=True)
    for name in ('leveldb', 'snappy'):
        pin = DEPENDENCIES[name]
        stem = name + '-' + pin['commit']
        archive = DEPS / (stem + '.tar.gz')
        if download:
            fetch(pin['url'], archive, pin['sha256'], 16*1024*1024)
        checked(archive, pin['sha256'])
        source = DEPS / stem
        if source.is_symlink():
            raise ValueError('linked native dependency')
        if not source.exists():
            with tarfile.open(archive) as package:
                package.extractall(DEPS, filter='data')
        digest = hashlib.sha256(json.dumps(inventory(source), sort_keys=True, separators=(',', ':')).encode()).hexdigest()
        if digest != pin['tree_sha256']:
            raise ValueError('native dependency differs: ' + name)
    if download:
        fetch(CEF['url'], DEPS / 'cef.tar.bz2', CEF['sha256'], CEF['bytes'])
        fetch(LOCK['zeroomega'][0], DEPS / 'zeroomega.zip', LOCK['zeroomega'][1])
        fetch(SOURCE_URL, DEPS / 'zeroomega-source.zip', SOURCE_SHA)
    checked(DEPS / 'cef.tar.bz2', CEF['sha256'])
    checked(DEPS / 'zeroomega-source.zip', SOURCE_SHA)
    checked(DEPS / 'zeroomega.zip', LOCK['zeroomega'][1])
    if not SDK.exists():
        with tarfile.open(DEPS / 'cef.tar.bz2') as archive:
            archive.extractall(DEPS, filter='data')
    tree = inventory(SDK)
    tree_hash = hashlib.sha256(json.dumps(tree, sort_keys=True, separators=(',', ':')).encode()).hexdigest()
    if tree_hash != CEF['tree_sha256']:
        raise ValueError('extracted SDK differs from pinned tree')
    raw = (DEPS / 'zeroomega.zip').read_bytes()
    report = inspect_bytes(raw, 'zeroomega')
    if report['declared_version'] != '3.5.2' or report['manifest_version'] != 3:
        raise ValueError('unexpected ZeroOmega manifest')
    extension = DEPS / 'zeroomega'
    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
        for member in archive.infolist():
            if member.is_dir():
                continue
            # inspect_bytes already checked archive paths, links and budgets.
            path = extension / member.filename
            for parent in (path, *path.parents):
                if parent.is_symlink():
                    raise ValueError('linked dependency')
                if parent == DEPS:
                    break
            data = archive.read(member)
            path.parent.mkdir(parents=True, exist_ok=True)
            if path.exists():
                if path.read_bytes() != data:
                    raise ValueError('existing extension differs')
            else:
                with path.open('xb') as out:
                    out.write(data)
    verify_extension_files(extension, {i.filename for i in archive.infolist() if not i.is_dir()})
    return extension


def preview_stamp(ref):
    tag = re.fullmatch(r'refs/tags/macos-preview-([0-9]{8})(?:\.([0-9]{2}))?', ref)
    if not tag or (tag[2] and int(tag[2]) < 2):
        return None
    try:
        datetime.datetime.strptime(tag[1], '%Y%m%d')
    except ValueError:
        return None
    return tag[1] + ('.' + tag[2] if tag[2] else '')


def plist(bundle, executable, identifier, helper=False):
    info = {'CFBundleExecutable': executable, 'CFBundleIdentifier': identifier,
            'CFBundleName': executable, 'CFBundlePackageType': 'APPL',
            'CFBundleVersion': '1', 'CFBundleShortVersionString': desktop.version(),
            'LSMinimumSystemVersion': CEF['minimum_macos'], 'NSHighResolutionCapable': True}
    if helper:
        info['LSUIElement'] = True
    else:
        info['CFBundleIconFile'] = APP_ICON.name
        # The preview tag is independent of VERSION. A development build
        # cannot claim to be the last published preview of the same version.
        stamp = preview_stamp(os.environ.get('GITHUB_REF', ''))
        if stamp and executable == 'StarryFish':
            info['StarryFishPreviewDate'] = stamp
    with (bundle / 'Contents/Info.plist').open('wb') as out:
        plistlib.dump(info, out)


def inventory(directory=APP):
    result = {}
    for path in sorted(directory.rglob('*')):
        name = path.relative_to(directory).as_posix()
        if path.is_symlink():
            if not path.resolve(strict=True).is_relative_to(directory.resolve()):
                raise ValueError('bundle link escapes output')
            result[name] = {'link': os.readlink(path)}
        elif path.is_file():
            with path.open('rb') as stream:
                result[name] = {'sha256': hashlib.file_digest(stream, 'sha256').hexdigest(),
                                'bytes': path.stat().st_size}
    return result


def verify_bundle():
    receipt = json.loads((BUILD / 'build-receipt.json').read_text())
    if receipt.get('desktop') != desktop.identity() or receipt['source_inputs'] != source_inputs():
        raise ValueError('source inputs changed; rebuild before testing')
    if inventory() != receipt['bundle']:
        raise ValueError('bundle bytes changed; rebuild before testing')
    for name, key in (('StarryFish', 'candidate_bundle'), ('StarryFishShellSmoke', 'smoke_bundle')):
        if inventory(BUILD / (name + '.app')) != receipt[key]:
            raise ValueError(name + ' bundle changed; rebuild before testing')
    return receipt


USER_SCRIPT_ASSETS = ROOT / 'app/src/bundled_assets'
USER_SCRIPT_ADAPTERS = ROOT / 'app/src/scripts'


SCRIPT_BUNDLES = {'Scripts': None, 'ScriptsBookmarks': 'bookmarks', 'ScriptsTranslation': 'translation'}


def user_script_members(only=None):
    raw = {}
    for name, digest in ASSET_HASHES.items():
        path = USER_SCRIPT_ASSETS / name
        if path.stat().st_size > 1024*1024:
            raise ValueError('fixed script asset exceeds budget')
        checked(path, digest)
        raw[name] = path.read_bytes()
    adapters = {}
    for path in sorted(USER_SCRIPT_ADAPTERS.iterdir()):
        if path.is_symlink() or not path.is_file() or path.stat().st_size > 1024*1024:
            raise ValueError('regular bounded script adapter required')
        adapters[path.name] = path.read_bytes()
    return assemble(raw, adapters, static_registration=True, only=only)


def package_bundle(executable, helper_executable, identifier, extension):
    app = BUILD / (executable + '.app')
    # Rebuild only our generated bundle. Never remove a user-selected path.
    if app.is_symlink():
        raise ValueError('linked output')
    if app.exists():
        shutil.rmtree(app)
    macos = app / 'Contents/MacOS'
    resources = app / 'Contents/Resources'
    frameworks = app / 'Contents/Frameworks'
    for path in (macos, resources, frameworks):
        path.mkdir(parents=True)
    shutil.copy2(BUILD / 'native' / executable, macos / executable)
    plist(app, executable, identifier)
    shutil.copytree(SDK / 'Release/Chromium Embedded Framework.framework',
                    frameworks / 'Chromium Embedded Framework.framework', symlinks=True)
    for suffix in ('', ' (Alerts)', ' (GPU)', ' (Plugin)', ' (Renderer)'):
        name = executable + ' Helper' + suffix
        helper = frameworks / (name + '.app')
        (helper / 'Contents/MacOS').mkdir(parents=True)
        shutil.copy2(BUILD / 'native' / helper_executable, helper / 'Contents/MacOS' / name)
        helper_identifier = identifier + '.helper' + ('.' + suffix.strip(' ()').lower() if suffix else '')
        plist(helper, name, helper_identifier, True)
    shutil.copytree(extension, resources / 'zeroomega')
    upstream = resources / 'UpstreamManifests'
    upstream.mkdir()
    original = (resources / 'zeroomega/manifest.json').read_bytes()
    (upstream / 'zeroomega.json').write_bytes(original)
    (resources / 'zeroomega/manifest.json').write_bytes(runtime_manifest(original, 'zeroomega'))
    if executable != 'StarryFishP0':
        for folder, only in SCRIPT_BUNDLES.items():
            scripts = resources / folder
            scripts.mkdir()
            for name, content in user_script_members(only).items():
                (scripts / name).write_bytes(runtime_manifest(content, 'Scripts') if name == 'manifest.json' else content)
                if name == 'manifest.json':
                    (upstream / (folder + '.json')).write_bytes(content)
        licenses = resources / 'Licenses'
        licenses.mkdir()
        for name in ('gbf-bookmark-MIT.txt', 'BLHXFY-MIT.txt', 'ZeroOmega-third-party.txt'):
            shutil.copy2(ROOT / 'licenses' / name, licenses / name)
        shutil.copy2(ROOT / 'LICENSE', resources / 'LICENSE')
        shutil.copy2(ROOT / 'THIRD_PARTY_NOTICES.md', resources / 'THIRD_PARTY_NOTICES.md')
    if executable == 'StarryFishP0':
        shutil.copy2(HOST / 'checks/probe.js', resources / 'probe.js')
    shutil.copy2(ROOT / 'assets/starryfish.png', resources / 'starryfish.png')
    shutil.copy2(APP_ICON, resources / APP_ICON.name)
    shutil.copy2(DEPS / 'zeroomega-source.zip', resources / 'ZeroOmega-v3.5.2-source.zip')
    shutil.copy2(SDK / 'LICENSE.txt', resources / 'CEF-LICENSE.txt')
    shutil.copy2(SDK / 'CREDITS.html', resources / 'CEF-CREDITS.html')
    subprocess.run(['codesign', '--force', '--deep', '--sign', '-', str(app)], check=True)
    subprocess.run(['codesign', '--verify', '--deep', '--strict', str(app)], check=True)
    return app


EMBEDDED_SOURCES = {
    **{name: ROOT / 'app/src' / filename for name, filename in PAGE_SCRIPTS.items()},
    'kInitialProxyOptions': ROOT / 'app/src/proxy_presets.config',
    'kHelperWindowBindingScript': ROOT / 'app/src/helper_window_binding.js',
    'kHelperReadyScript': HOST / 'src/helper_ready.js',
    'kArcarumWindowScript': HOST / 'src/arcarum_window.js',
    'kTarouDebuggerBindingScript': ROOT / 'app/src/tarou_debugger_binding.js',
}


def generate_scripts():
    generated = BUILD / 'generated'
    generated.mkdir(parents=True, exist_ok=True)
    header = '#pragma once\n'
    for name, path in EMBEDDED_SOURCES.items():
        content = path.read_text(encoding='utf-8')
        if ')sfproxy"' in content:
            raise ValueError('embedded script delimiter collision')
        header += 'inline constexpr char ' + name + '[] = R"sfproxy(' + content + ')sfproxy";\n'
    (generated / 'embedded_scripts.h').write_text(header, encoding='utf-8')
    content = (HOST / 'src/zeroomega_idb_fixture.js').read_text(encoding='utf-8')
    if ')sfidb"' in content:
        raise ValueError('IndexedDB fixture delimiter collision')
    (generated / 'indexed_db_scripts.h').write_text('#pragma once\ninline constexpr char kZeroOmegaIdbFixture[] = R"sfidb(' + content + ')sfidb";\n', encoding='utf-8')
    header = '#pragma once\nnamespace starryfish::mac {\n'
    for role, name in (('zeroomega', 'ZeroOmega'), ('Scripts', 'Scripts')):
        value = bundled_extensions()[role]
        for field, suffix in (('public_key', 'Key'), ('id', 'Id')):
            header += 'inline constexpr char k' + name + suffix + '[] = ' + json.dumps(value[field]) + ';\n'
    (generated / 'bundled_extensions.h').write_text(header + '}\n', encoding='utf-8')


def source_inputs():
    # Enumerate the three source directories explicitly. Never descend into
    # downloaded SDKs, build output, signing state or runtime fixtures.
    sources = [p for p in HOST.iterdir() if p.suffix in ('.py', '.json', '.txt') and not p.name.startswith('.')]
    for directory in ('src', 'checks', 'resources'):
        sources.extend(p for p in (HOST / directory).rglob('*') if p.is_file()
                       and not any(part.startswith('.') or part == '__pycache__' for part in p.relative_to(HOST).parts)
                       and p.suffix != '.pyc')
    sources.extend(desktop.shared_files())
    sources.extend(desktop.cef_files())
    sources.extend([APP_ICON, ROOT / 'app/src/profile_name.cpp', ROOT / 'tools/fetch_dependencies.py',
                    ROOT / 'assets/starryfish.png', ROOT / 'app/tools/component_package.py',
                    ROOT / 'app/tools/bookmark_config.py'])
    for name in ('backup', 'backup_data', 'backup_capture', 'backup_restore', 'backup_rekey', 'backup_preview'):
        sources.append(ROOT / 'app/src' / (name + '.cpp'))
    sources.extend(EMBEDDED_SOURCES.values())
    sources.extend(USER_SCRIPT_ADAPTERS.iterdir())
    sources.extend(USER_SCRIPT_ASSETS / name for name in ASSET_HASHES)
    sources.extend([ROOT / 'LICENSE', ROOT / 'licenses/ZeroOmega-third-party.txt',
                    ROOT / 'app/tools/user_script_package.py', ROOT / 'licenses/gbf-bookmark-MIT.txt',
                    ROOT / 'licenses/BLHXFY-MIT.txt', ROOT / 'licenses/LevelDB-BSD.txt', ROOT / 'licenses/Snappy-BSD.txt', ROOT / 'THIRD_PARTY_NOTICES.md'])
    result = {}
    for path in sorted(set(sources)):
        if path.is_symlink() or not path.is_file():
            raise ValueError('Missing or linked macOS build input')
        result[path.relative_to(ROOT).as_posix()] = hashlib.sha256(path.read_bytes()).hexdigest()
    return result


def build():
    before = source_inputs()
    shared = desktop.identity()
    extension = prepare()
    generate_scripts()
    subprocess.run(['cmake', '-S', str(HOST), '-B', str(BUILD / 'native'), '-G', 'Ninja',
                    '-DCMAKE_BUILD_TYPE=Release', '-DCEF_ROOT=' + str(SDK),
                    '-DLEVELDB_ROOT=' + str(DEPS / ('leveldb-' + DEPENDENCIES['leveldb']['commit'])),
                    '-DSNAPPY_ROOT=' + str(DEPS / ('snappy-' + DEPENDENCIES['snappy']['commit']))], check=True)
    subprocess.run(['cmake', '--build', str(BUILD / 'native'), '-j', '4'], check=True)
    subprocess.run(['ctest', '--test-dir', str(BUILD / 'native'), '--output-on-failure'], check=True)
    package_bundle('StarryFishP0', 'StarryFishP0Helper', 'org.starryfish.p0', extension)
    candidate = package_bundle('StarryFish', 'StarryFishHelper', 'org.starryfish.browser', extension)
    smoke = package_bundle('StarryFishShellSmoke', 'StarryFishHelper', 'org.starryfish.shell-smoke', extension)
    if before != source_inputs() or shared != desktop.identity():
        raise ValueError('Source changed during build; no valid receipt')
    receipt = {'schema':1, 'kind':'DEVELOPMENT_P0_NOT_RELEASE', 'cef':CEF,
               'closed_storage_dependencies': {name: DEPENDENCIES[name] for name in ('leveldb', 'snappy')},
               'development_signing': {'kind': 'AD_HOC', 'keychain_import': False,
                                       'keychain_cross_build_authorization_verified': False,
                                       'public_distribution': False},
               'zeroomega_sha256':LOCK['zeroomega'][1],
               'candidate_bundle':inventory(candidate), 'smoke_bundle':inventory(smoke),
               'desktop':shared, 'source_inputs':before, 'bundle':inventory()}
    (BUILD / 'build-receipt.json').write_text(json.dumps(receipt, sort_keys=True, indent=2) + '\n')
    print('Built development probe:', APP)
    print('Built incomplete development candidate:', candidate)
    print('Built isolated shell smoke fixture:', smoke)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('action', choices=('fetch', 'build', 'prepare', 'verify'))
    args = parser.parse_args()
    if args.action == 'build':
        build()
    elif args.action == 'verify':
        verify_bundle()
        print('PASS macOS source and bundle identity only')
    else:
        prepare(args.action == 'fetch')
