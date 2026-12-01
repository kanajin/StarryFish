"""Explicit latest upstream HTTPS + native install integration; no browser or keychain."""
from pathlib import Path
import hashlib
import json
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from build import BUILD, verify_bundle


def main():
    os.umask(0o077)
    verify_bundle()
    executable = BUILD / 'native/HelperDownloadChecks'
    digest = hashlib.sha256(executable.read_bytes()).hexdigest()
    with tempfile.TemporaryDirectory(prefix='helper-network-synthetic-', dir=BUILD) as temporary:
        state = Path(temporary) / 'state'
        state.mkdir(mode=0o700)
        try:
            result = subprocess.run([str(executable), '--latest', str(state)], capture_output=True, timeout=270)
            passed = result.returncode == 0 and result.stdout == b'PASS latest pair fetched and committed in isolated storage\n'
            sources = json.loads((state / 'Components/Current/source.json').read_text()) if passed else None
        except subprocess.TimeoutExpired:
            passed = False;sources = None
    verify_bundle()
    passed = passed and hashlib.sha256(executable.read_bytes()).hexdigest() == digest
    report = {'schema': 2, 'passed': passed, 'synthetic_storage_only': True, 'public_https': True, 'sources': sources,
              'native_check_sha256': digest}
    (BUILD / 'helper-download-result.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
