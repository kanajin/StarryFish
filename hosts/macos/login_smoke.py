"""Native login windows and recovery against synthetic public-origin documents."""
from pathlib import Path
import json
import os
import signal
import subprocess
import tempfile
from build import BUILD, verify_bundle

EXPECTED = {'login_document', 'login_source_context', 'login_bridge', 'login_grace', 'login_opener', 'login_single_reload',
            'login_hidden_setup', 'login_hidden_no_reload', 'login_admission_scope', 'login_navigation_setup',
            'login_navigation_cancel', 'login_retry_setup', 'login_new_intent_cancel', 'login_bad_intent_setup',
            'login_bridge_requires_intent', 'login_no_replay', 'login_form_resources'}


def main():
    os.umask(0o077)
    receipt = verify_bundle()
    with tempfile.TemporaryDirectory(prefix='login-synthetic-', dir=BUILD) as temporary:
        root = Path(temporary) / 'state'
        root.mkdir(mode=0o700)
        executable = BUILD / 'StarryFishShellSmoke.app/Contents/MacOS/StarryFishShellSmoke'
        process = subprocess.Popen([str(executable), str(root), '12345', 'login'], stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE, text=True, start_new_session=True)
        timeout = False
        try:
            output, _ = process.communicate(timeout=55)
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
            if line.startswith(('SHELL diagnostic_bookmark_popup=', 'SHELL diagnostic_navigation_denied=', 'SHELL diagnostic_load_error=')):
                print(line[:120])
            if line.startswith('LOGIN ') and '=' in line:
                key, value = line[6:].split('=', 1)
                if key in EXPECTED:
                    checks[key] = checks.get(key, True) and value == '1'
                elif key.startswith('diagnostic_'):
                    print(line[:120])
    verify_bundle()
    passed = process.returncode == 0 and not timeout and all(checks.get(key) for key in EXPECTED)
    result = {'schema': 1, 'passed': passed, 'synthetic_only': True, 'returncode': process.returncode, 'timeout': timeout,
              'checks': checks, 'executable': receipt['smoke_bundle']['Contents/MacOS/StarryFishShellSmoke']}
    (BUILD / 'login-result.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
