"""Exercise helpers and the native local importer in disposable profiles.

Helpers are downloaded locally, never copied into an application bundle.
Preparation and restart activation use the product component store. Every
browser phase uses a temporary marker and mock keychain, never real profiles.
"""
from pathlib import Path
import io
import json
import os
import signal
import subprocess
import tempfile
import zipfile

from build import BUILD, DEPS, LOCK, checked, fetch, inspect_bytes, inventory, verify_bundle
from checks.foreground import communicate_with_foreground

EXPECTED = {'helper_target', 'helper_tarou', 'helper_arcarum', 'helper_target_retained', 'helper_host_target_attached',
            'helper_debugger_policy', 'helper_debugger_status', 'helper_debugger_viewports',
            'helper_debugger', 'helper_network_event', 'helper_host_coexist', 'helper_debugger_detached', 'helper_host_after_detach',
            'helper_storage_tarou', 'helper_storage_arcarum', 'helper_layout_restore', 'helper_panel_token', 'helper_panel_layout',
            'helper_panel_document', 'helper_navigation_scope', 'helper_singleton_retire', 'helper_retry_document', 'helper_window_api', 'helper_window_source', 'helper_window_document',
            'helper_window_scope', 'helper_window_closed', 'helper_window_nested', 'helper_window_foreign', 'helper_window_unknown',
            'helper_window_noopener', 'helper_window_capacity', 'helper_window_released', 'helper_window_replaced',
            'helper_window_arcarum_api', 'helper_window_arcarum_source', 'helper_window_arcarum_document', 'helper_window_download',
            'helper_worker_panel_api', 'helper_worker_panel_reused',
            'helper_renderer_crash_requested', 'helper_aux_crash_requested', 'helper_aux_renderer_terminated',
            'helper_crash_storage_retained', 'helper_crash_recovered',
            'helper_controller_crash_requested', 'helper_controller_revoked', 'helper_controller_recovered', 'helper_controller_read_only',
            'helper_game_crash_requested', 'helper_game_crash_revoked', 'helper_game_crash_recovered',
            'helper_crash_cooldown_present', 'helper_crash_cooldown_cleared',
            'helper_failure_cancels_pending', 'helper_failure_stays_failed', 'helper_window_source_revoked'}


def prepare_fixture(root):
    for role in ('tarou', 'arcarum-dungeon'):
        archive = DEPS / (role + '.zip')
        fetch(LOCK[role][0], archive, LOCK[role][1])
        checked(archive, LOCK[role][1])
        raw = archive.read_bytes()
        (root / (role + '.zip')).write_bytes(raw)
        report = inspect_bytes(raw, role)
        if report['manifest_version'] != 3 or report['files_outside_manifest_root']:
            raise ValueError('unexpected helper layout')
        prefix = report['manifest_path'][:-len('manifest.json')]
        target = root / role
        target.mkdir(mode=0o700)
        with zipfile.ZipFile(io.BytesIO(raw)) as package:
            for member in package.infolist():
                if member.is_dir():
                    continue
                name = member.filename[len(prefix):]
                output = target / name
                output.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
                with output.open('xb') as file:
                    file.write(package.read(member))
    (root / 'helper-fixture').write_text('StarryFish fixed helper fixture v1\n')


def run_phase(state, fixtures, phase):
    app = BUILD / 'StarryFishShellSmoke.app'
    process = subprocess.Popen([str(app / 'Contents/MacOS/StarryFishShellSmoke'), str(state), '12345', phase, str(fixtures)],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, start_new_session=True)
    timeout = False
    try:
        output, _ = communicate_with_foreground(process, app, timeout=60)
    except subprocess.TimeoutExpired:
        timeout = True
        os.killpg(process.pid, signal.SIGTERM)
        try:
            output, _ = process.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            output, _ = process.communicate(timeout=3)
    checks = {}
    for line in output.splitlines():
        if line.startswith('SHELL ') and '=' in line:
            key, value = line[6:].split('=', 1)
            if key in EXPECTED | {'helper_disconnect_ui', 'helper_install_prepared', 'helper_install_close_deferred', 'helper_runtime_failure', 'helper_failure_detected', 'helper_restore_prepared', 'helper_restore_close_deferred'}:
                checks[key] = checks.get(key, True) and value == '1'
            elif key.startswith('diagnostic_helper_') or key == 'diagnostic_load_error':
                print(line[:120])
    required = EXPECTED | ({'helper_install_prepared', 'helper_install_close_deferred'} if phase == 'helpers' else set())
    if phase == 'helpers-failed':
        required = {'helper_debugger_policy', 'helper_target', 'helper_layout_restore', 'helper_runtime_failure', 'helper_failure_detected', 'helper_restore_prepared', 'helper_restore_close_deferred'}
    elif phase != 'helpers':
        required.add('helper_disconnect_ui')
    store = subprocess.run([str(BUILD / 'native/ComponentStoreChecks'), str(state), 'inspect'], capture_output=True, text=True, timeout=10)
    checks['helper_store'] = store.returncode == 0 and store.stdout == ('EMPTY PENDING\n' if phase == 'helpers' else 'CURRENT PENDING\n' if phase == 'helpers-failed' else 'CURRENT SETTLED\n')
    required.add('helper_store')
    return {'phase': phase, 'passed': process.returncode == 0 and not timeout and all(checks.get(k) for k in required),
            'returncode': process.returncode, 'timeout': timeout, 'checks': checks}

def prepare_online_fixture(root, state, fixtures):
    # Synthetic metadata with unchanged known packages; the app commits v2 on
    # its next startup, retaining the extension ID and profile storage.
    tarou_url = LOCK['tarou'][0]
    tag, name = tarou_url.split('/')[-2:]
    commit = LOCK['arcarum-dungeon'][0].rsplit('/', 1)[1]
    tarou_api = 'https://api.github.com/repos/Waaatanuki/Chrome-Extension-Tarou'
    arc_api = 'https://api.github.com/repos/Aureth/arcarumDungeon'
    def response(url, body=None, status=200, **extra):
        return {'url': url, 'status': status, 'limit': 1024*1024, 'body': json.dumps(body), **extra}
    release = {'id': 1, 'draft': False, 'prerelease': False, 'tag_name': tag,
               'html_url': 'https://github.com/Waaatanuki/Chrome-Extension-Tarou/releases/tag/' + tag,
               'assets': [{'id': 2, 'name': name, 'size': (fixtures / 'tarou.zip').stat().st_size,
                           'state': 'uploaded', 'browser_download_url': tarou_url, 'digest': 'sha256:' + LOCK['tarou'][1]}]}
    steps = [response(tarou_api + '/releases/latest', release),
             response(tarou_url, file=str(fixtures / 'tarou.zip'), limit=64*1024*1024),
             response(arc_api + '/releases/latest', status=404),
             response(arc_api, {'full_name': 'Aureth/arcarumDungeon', 'default_branch': 'synthetic'}),
             response(arc_api + '/commits/synthetic', {'sha': commit, 'url': arc_api + '/commits/' + commit}),
             response(LOCK['arcarum-dungeon'][0], file=str(fixtures / 'arcarum-dungeon.zip'), limit=64*1024*1024)]
    path = root / 'source-steps.json';path.write_text(json.dumps(steps))
    result = subprocess.run([str(BUILD / 'native/HelperSourceChecks'), str(path), 'prepare', str(state)],
                            capture_output=True, text=True, timeout=15, check=True)
    record = json.loads(result.stdout)
    if record['identity'] != 'PUBLIC_HTTPS_NOT_AUTHOR_SIGNATURE':
        raise ValueError('unexpected synthetic source record')
    return record


def prepare_failed_fixture(root, state, fixtures):
    # Only this disposable copy fails module initialization. Original fixtures
    # remain unchanged, and the normal importer validates the synthetic ZIP.
    path = root / 'failed-tarou.zip'
    target = 'Chrome-Extension-Tarou/assets/logic-Cvhg1Vbi.js'
    with zipfile.ZipFile(fixtures / 'tarou.zip') as source, zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_DEFLATED) as output:
        if target not in source.namelist():
            raise ValueError('missing synthetic failure target')
        for entry in source.infolist():
            output.writestr(entry, b"throw new Error('Synthetic helper initialization failure');\n" if entry.filename == target else source.read(entry))
    subprocess.run([str(BUILD / 'native/ComponentStoreChecks'), str(state), 'prepare', str(path), str(fixtures / 'arcarum-dungeon.zip')],
                   capture_output=True, timeout=15, check=True)


def main():
    os.umask(0o077)
    receipt = verify_bundle()
    phases = []
    with tempfile.TemporaryDirectory(prefix='helper-synthetic-', dir=BUILD) as temporary:
        root = Path(temporary).resolve()
        state, fixtures = root / 'state', root / 'fixtures'
        state.mkdir(mode=0o700)
        fixtures.mkdir(mode=0o700)
        prepare_fixture(fixtures)
        original = inventory(fixtures)
        for phase in ('helpers', 'helpers-installed', 'helpers-resume', 'helpers-failed', 'helpers-restored'):
            if phase == 'helpers-resume':
                try:
                    source_record = prepare_online_fixture(root, state, fixtures)
                except (OSError, ValueError, subprocess.SubprocessError):
                    phases.append({'phase': phase, 'passed': False, 'checks': {'helper_update_prepared': False}})
                    break
            if phase == 'helpers-failed':
                try:
                    previous_export = (state / 'HelperDownloads-resume/export.png').read_bytes()
                    prepare_failed_fixture(root, state, fixtures)
                except (OSError, ValueError, subprocess.SubprocessError):
                    phases.append({'phase': phase, 'passed': False, 'checks': {'helper_failure_prepared': False}})
                    break
            result = run_phase(state, fixtures, phase)
            result['checks']['original_files_unchanged'] = original == inventory(fixtures)
            result['passed'] = result['passed'] and result['checks']['original_files_unchanged']
            if phase in ('helpers-resume', 'helpers-restored'):
                current = state / 'Components/Current'
                if phase == 'helpers-resume':
                    result['checks']['helper_update_prepared'] = True
                else:
                    result['checks']['helper_restored_archives'] = all((current / (role + '.zip')).read_bytes() == (fixtures / (role + '.zip')).read_bytes() for role in ('tarou', 'arcarum-dungeon'))
                    result['checks']['helper_prior_export_retained'] = (state / 'HelperDownloads-resume/export.png').read_bytes() == previous_export
                    result['passed'] = result['passed'] and result['checks']['helper_restored_archives'] and result['checks']['helper_prior_export_retained']
                try:
                    result['checks']['helper_source_retained'] = not (current / 'source.json').is_symlink() and json.loads((current / 'source.json').read_text()) == source_record
                except (OSError, ValueError):
                    result['checks']['helper_source_retained'] = False
                result['passed'] = result['passed'] and result['checks']['helper_source_retained']
            phases.append(result)
            if not result['passed']:
                break
    verify_bundle()
    passed = len(phases) == 5 and all(phase['passed'] for phase in phases)
    result = {'schema': 2, 'synthetic_only': True, 'passed': passed, 'phases': phases,
              'executable': receipt['smoke_bundle']['Contents/MacOS/StarryFishShellSmoke'],
              'helper_archives': {role: LOCK[role][1] for role in ('tarou', 'arcarum-dungeon')}}
    (BUILD / 'helper-result.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
