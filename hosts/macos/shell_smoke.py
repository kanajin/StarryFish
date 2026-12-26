"""Run the separately compiled client shell against disposable localhost data."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
import os
import signal
import shutil
import sqlite3
import subprocess
import tempfile
import threading
import time

from build import BUILD, ROOT, inventory, verify_bundle
from checks.foreground import communicate_with_foreground
from checks.process_lifecycle import wait_owned_session_exit

APP = BUILD / 'StarryFishShellSmoke.app'
EXPECTED = {'initial', 'pinned', 'tabs', 'favicon', 'theme_layout', 'two_layouts', 'close_tab', 'geometry', 'settings_restored', 'overlap', 'middle_guard', 'keyboard', 'proxy_presets', 'proxy_restore', 'proxy_selection', 'proxy_current', 'proxy_navigation', 'proxy_reconnect', 'dual_geometry', 'dual_pointer', 'dual_same_url', 'dual_no_auto_copy', 'dual_copy', 'dual_source_guard', 'dual_proxy_refresh', 'dual_close', 'dual_lifecycle'}
EXPECTED.update({'dual_unexpected_close','zoom_independent','zoom_navigation','helper_empty_scope','crop_zoom_secondary_viewport'})
EXPECTED.update({'download_pause', 'download_resume'})
EXPECTED.update({'download_blob_fixture','download_blob_input','download_blob_complete','download_address','download_history','download_history_restored','download_quarantine','download_fixture_ready','download_input','download_name','download_complete','download_partial_hidden','download_dialog_cancel','download_progress_cancel','download_shortcut','download_tab_reuse','download_ui','download_ui_guard','download_files'})
EXPECTED.update({'crop_restored','crop_zoom_geometry','crop_zoom_viewport','crop_menu_geometry','crop_viewport','crop_moba_geometry','crop_menu_visible','crop_restore','private_crop'})
EXPECTED.update({'bookmark_input', 'bookmark_script_blocked', 'bookmark_fixture_ready', 'bookmark_no_script_tab', 'bookmark_background_tab', 'bookmark_opener', 'bookmark_close_preserves_source'})
EXPECTED.update({'builtin_scripts', 'builtin_storage', 'builtin_bridge', 'builtin_shared_storage', 'builtin_reload'})
EXPECTED.update({'cache_cookie_seed_body', 'cache_cookie_seed', 'cache_restored', 'cache_cold_body', 'cache_cold', 'cache_hot_body', 'cache_hot', 'cache_cookie_body', 'cache_private_body', 'cache_credentials_private', 'cache_disabled_body', 'cache_disabled', 'cache_clear', 'cache_after_clear_body', 'cache_after_clear'})
EXPECTED.update({'capture_rolling', 'capture_ready', 'capture_http', 'capture_stop_cd', 'capture_clear_cd', 'cd_stop_capture', 'capture_consumers_detach', 'capture_ordinary_fetch', 'capture_leave_game', 'capture_return_game'})
EXPECTED.update({'cd_default', 'cd_passive', 'cd_geometry', 'cd_main', 'cd_secondary',
                 'cd_source_guard', 'cd_route_reset', 'cd_disable', 'cd_reopen', 'cd_close_source'})
EXPECTED.update({'display_restored', 'display_menu', 'display_primary', 'display_secondary',
                 'display_on_main', 'display_on_secondary', 'display_off_main', 'display_off_secondary',
                 'display_reload_main', 'display_reload_secondary', 'display_ordinary', 'display_origin_guard'})


class Fixture(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path in ('/download-complete', '/download-dialog-cancel', '/download-cancel'):
            self.send_response(200)
            self.send_header('Content-Type', 'application/octet-stream')
            self.send_header('Content-Disposition', 'attachment; filename="../../protected.txt"')
            self.send_header('Content-Length', str(1024*1024 if self.path == '/download-cancel' else 65536))
            self.send_header('Cache-Control', 'no-store')
            self.end_headers()
            try:
                if self.path == '/download-cancel':
                    for _ in range(256):
                        self.wfile.write(b'd' * 4096); self.wfile.flush(); time.sleep(0.02)
                else:
                    self.wfile.write(b'd' * 65536)
            except (BrokenPipeError, ConnectionResetError):
                pass
            return
        body = b'<!doctype html><meta charset="utf-8"><link rel="icon" href="/icon.png"><title>Synthetic shell fixture</title><h1>StarryFish synthetic shell fixture</h1>'
        if self.path == '/icon.png':
            body = (ROOT / 'assets/starryfish.png').read_bytes()
        self.send_response(200 if self.path in ('/home', '/icon.png') else 404)
        self.send_header('Content-Type', 'image/png' if self.path == '/icon.png' else 'text/html; charset=utf-8')
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *_):
        pass


def run_phase(root, port, phase):
    started = time.monotonic()
    process = subprocess.Popen([str(APP / 'Contents/MacOS/StarryFishShellSmoke'), str(root), str(port), phase],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, start_new_session=True)
    timed_out = False
    try:
        output, errors = communicate_with_foreground(process, APP, timeout=45)
    except subprocess.TimeoutExpired:
        timed_out = True
        os.killpg(process.pid, signal.SIGTERM)
        try:
            output, errors = process.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            output, errors = process.communicate(timeout=3)
    checks = {}
    session = wait_owned_session_exit(process.pid)
    for line in output.splitlines():
        if line.startswith('SHELL ') and '=' in line:
            key, value = line[6:].split('=', 1)
            if key in EXPECTED or key in {'ready', 'timeout'}:
                checks[key] = checks.get(key, True) and value == '1'
    downloads = root / ('Downloads-' + phase)
    checks['download_files'] = (downloads.is_dir() and not downloads.is_symlink() and downloads.stat().st_mode & 0o777 == 0o700 and {p.name for p in downloads.iterdir()} == {'complete.bin', 'protected.txt', 'export.json'} and (downloads / 'complete.bin').read_bytes() == b'd' * 65536 and (downloads / 'export.json').read_text() == '{"synthetic_export":true}' and (downloads / 'protected.txt').read_text() == 'synthetic existing file\n' and all(not p.is_symlink() and p.stat().st_mode & 0o777 == 0o600 for p in downloads.iterdir()))
    state = root / 'window.state'
    checks['settings_saved'] = state.is_file() and state.read_text().splitlines() == ['SF-MAC-WINDOW-1', '1200 800 1 1']
    profiles = list((root / 'Profiles').glob('p-*'))
    checks['download_history'] = False
    checks['download_history_restored'] = False
    try:
        quarantine = subprocess.run(['/usr/bin/xattr', '-p', 'com.apple.quarantine', str(downloads / 'complete.bin')], capture_output=True, timeout=5)
        checks['download_quarantine'] = quarantine.returncode == 0 and bool(quarantine.stdout.strip())
    except OSError:
        checks['download_quarantine'] = False
    histories = list((profiles[0] / 'Browser').rglob('History')) if len(profiles) == 1 else []
    if session['verified'] and len(histories) == 1 and histories[0].is_file() and not histories[0].is_symlink():
        with sqlite3.connect(histories[0].as_uri() + '?mode=ro', uri=True) as history:
            rows = history.execute('SELECT target_path,state,received_bytes,total_bytes FROM downloads').fetchall()
        checks['download_history'] = (any(path == str(downloads / 'complete.bin') and state == 1 and received == total == 65536 for path,state,received,total in rows) and
                                      any(path == str(downloads / 'cancel.bin') and state == 2 and total == 1024*1024 for path,state,received,total in rows) and
                                      any(path == str(downloads / 'export.json') and state == 1 for path,state,received,total in rows))
        previous = [] if phase == 'fresh' else ['fresh'] if phase == 'resume' else ['fresh','resume']
        checks['download_history_restored'] = all(any(path == str(root / ('Downloads-' + earlier) / 'complete.bin') and state == 1 and received == total == 65536 for path,state,received,total in rows) for earlier in previous)
    checks['proxy_record'] = len(profiles) == 1 and (profiles[0] / 'proxy-choice.state').is_file() and (profiles[0] / 'proxy-choice.state').read_text() == 'GBWV-PROXY-2\n646972656374 0\n'
    checks['private_proxy_record'] = len(profiles) == 1 and (profiles[0] / 'proxy-choice.state').is_file() and (profiles[0] / 'proxy-choice.state').stat().st_mode & 0o777 == 0o600
    checks['private_settings'] = state.is_file() and state.stat().st_mode & 0o777 == 0o600
    panes = root / 'panes.state'
    # The fixture opens dual view from a 640-point window with a 76-point tool rail.
    checks['private_panes'] = (panes.is_file() and not panes.is_symlink() and
                               panes.stat().st_mode & 0o777 == 0o600 and
                               panes.read_text().splitlines() == ['SF-MAC-PANES-1', '0 564'])
    crop = root / 'crop.state'
    checks['private_crop'] = (crop.is_file() and not crop.is_symlink() and crop.stat().st_mode & 0o777 == 0o600 and crop.read_text() == 'SF-MAC-CROP-2\n0 0 80\n')
    display = root / 'display.state'
    checks['private_display'] = (display.is_file() and not display.is_symlink() and
                                 display.stat().st_mode & 0o777 == 0o600 and
                                 display.read_text() == 'SF-MAC-DISPLAY-1\n1\n')
    cache_settings = root / 'cache.state'
    checks['private_cache_settings'] = (cache_settings.is_file() and not cache_settings.is_symlink() and
                                        cache_settings.stat().st_mode & 0o777 == 0o600 and
                                        cache_settings.read_text() == 'STARRYFISH-CACHE-OFF\n')
    cache_root = root / 'StaticCache'
    cache_files = list(cache_root.glob('*.sfc'))
    checks['private_cache_files'] = (cache_root.is_dir() and not cache_root.is_symlink() and
                                     cache_root.stat().st_mode & 0o777 == 0o700 and len(cache_files) == 1 and
                                     not cache_files[0].is_symlink() and cache_files[0].stat().st_mode & 0o777 == 0o600 and
                                     cache_files[0].read_bytes().startswith(b'STARRYFISH-CACHE-1\n') and
                                     b'synthetic-secret' not in cache_files[0].read_bytes() and
                                     b'synthetic_cache' not in cache_files[0].read_bytes())
    if process.returncode:
        for line in output.splitlines():
            if line.startswith(('SHELL diagnostic_', 'SHELL load_error=')):
                print(line)
        diagnostic = root / 'synthetic-cef.log'
        if diagnostic.is_file():
            for line in diagnostic.read_text(errors='replace').splitlines():
                if 'FATAL' in line or 'Check failed' in line:
                    print(line[:1000])
    required = EXPECTED | {'settings_saved', 'private_settings', 'proxy_record', 'private_proxy_record', 'private_panes', 'private_display'}
    passed = not timed_out and process.returncode == 0 and session['verified'] and all(checks.get(key) for key in required)
    # Browser stderr can include internal URLs and profile paths; never persist it.
    return {'phase': phase, 'passed': passed, 'timeout': timed_out, 'returncode': process.returncode,
            'session_exit': session,
            'elapsed_seconds': round(time.monotonic()-started, 2), 'checks': checks}


def main():
    global APP
    receipt = verify_bundle()
    if inventory(APP) != receipt['smoke_bundle']:
        raise ValueError('smoke bundle changed; rebuild first')
    server = ThreadingHTTPServer(('127.0.0.1', 0), Fixture)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    phases = []
    relocated = False
    original_absent = False
    try:
        with tempfile.TemporaryDirectory(prefix='shell-synthetic-', dir=BUILD) as temporary:
            root = Path(temporary).resolve()
            root.chmod(0o700)
            for phase in ('fresh', 'resume', 'uncertain'):
                if phase == 'uncertain':
                    records = list((root / 'Profiles').glob('p-*/proxy-choice.state'))
                    if len(records) != 1 or records[0].is_symlink():
                        raise ValueError('synthetic proxy record missing')
                    records[0].write_text('GBWV-PROXY-2\n' + 'missing synthetic'.encode().hex() + ' 1\n')
                if phase == 'resume':
                    original = APP
                    move = Path(tempfile.mkdtemp(prefix='shell-relocated-', dir=BUILD)).resolve()
                    copied, held = move / 'Renamed Shell.app', move / 'original-held.app'
                    shutil.copytree(original, copied, symlinks=True)
                    if inventory(copied) != receipt['smoke_bundle']:
                        raise ValueError('relocated bundle content differs')
                    original.rename(held)
                    APP = copied
                    try:
                        original_absent = not original.exists()
                        phases.append(run_phase(root, server.server_port, phase))
                        relocated = original_absent and phases[-1]['passed']
                    finally:
                        APP = original
                        if original.exists():
                            raise ValueError('original bundle path appeared; retained relocation evidence')
                        held.rename(original)
                    if relocated and {p.name for p in move.iterdir()} == {'Renamed Shell.app'}:
                        shutil.rmtree(move)
                else:
                    phases.append(run_phase(root, server.server_port, phase))
                if not phases[-1]['passed']:
                    break
            if len(phases) == 3 and all(phase['passed'] for phase in phases):
                for name in ('cd-strip-dark.png', 'cd-strip-light.png'):
                    artifact = root / name
                    if artifact.is_symlink() or not artifact.is_file() or artifact.stat().st_mode & 0o777 != 0o600:
                        raise ValueError('invalid synthetic overlay render')
                    data = artifact.read_bytes()
                    if not data.startswith(b'\x89PNG\r\n\x1a\n') or len(data) > 1024 * 1024:
                        raise ValueError('invalid synthetic overlay image')
                    (BUILD / name).write_bytes(data)
    finally:
        server.shutdown()
        server.server_close()
    verify_bundle()
    if inventory(APP) != receipt['smoke_bundle']:
        raise ValueError('smoke bundle changed during test')
    passed = relocated and original_absent and len(phases) == 3 and all(phase['passed'] for phase in phases)
    report = {'schema': 2, 'synthetic_only': True, 'passed': passed, 'phases': phases,
              'relocated_runtime_verified': relocated, 'original_bundle_absent_during_resume': original_absent,
              'executable': receipt['smoke_bundle']['Contents/MacOS/StarryFishShellSmoke']}
    (BUILD / 'shell-result.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
