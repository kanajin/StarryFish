"""Activate an owned smoke bundle when its native window needs focus."""
import subprocess
import time


def communicate_with_foreground(process, app, timeout):
    deadline = time.monotonic() + timeout
    while True:
        try:
            return process.communicate(timeout=min(0.25, deadline - time.monotonic()))
        except subprocess.TimeoutExpired as error:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise
            if b'SHELL activation_requested=1\n' not in (error.output or b''):
                continue
        # Ask Launch Services to activate the exact test bundle. The native
        # checks still require actual foreground/key-window state.
        if process.poll() is None:
            try:
                result = subprocess.run(['/usr/bin/open', '-a', str(app)],
                                        capture_output=True, timeout=min(4, remaining))
                if result.returncode:
                    print(f'SHELL diagnostic_activation_open={result.returncode}')
            except subprocess.TimeoutExpired:
                print('SHELL diagnostic_activation_open=timeout')
        return process.communicate(timeout=max(0, deadline - time.monotonic()))
