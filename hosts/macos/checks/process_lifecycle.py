"""Test-only exit check for processes launched with start_new_session=True.

No paths/arguments or profile data are inspected. This covers the controlled
session, not escaped descendants, other host instances or a capture lease.
"""
import ctypes
import errno
import functools
import os
import time


@functools.lru_cache(maxsize=1)
def _listpids():
    library = ctypes.CDLL('/usr/lib/libproc.dylib', use_errno=True)
    function = library.proc_listpids
    function.argtypes = [ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_int]
    function.restype = ctypes.c_int
    return function


def _members(leader):
    pids = (ctypes.c_int * 8192)()
    # PROC_UID_ONLY = 4 in the macOS public sys/proc_info.h.
    size = _listpids()(4, os.geteuid(), pids, ctypes.sizeof(pids))
    if size <= 0 or size >= ctypes.sizeof(pids) or size % ctypes.sizeof(ctypes.c_int):
        raise OSError('synthetic process inventory unavailable or truncated')
    values = set(pid for pid in pids[:size // ctypes.sizeof(ctypes.c_int)] if pid > 0)
    if os.getpid() not in values:
        raise OSError('synthetic process inventory incomplete')
    members = []
    stable = True
    for pid in values:
        try:
            if os.getsid(pid) == leader:
                members.append(pid)
        except OSError as error:
            if error.errno != errno.ESRCH:
                raise
            # A vanished parent might have forked after the PID snapshot.
            stable = False
    return sorted(members), stable


def wait_owned_session_exit(leader, timeout=5):
    if not isinstance(leader, int) or leader <= 1 or leader in (os.getpid(), os.getsid(0)) or not 0 < timeout <= 5:
        raise ValueError('a controlled, separate synthetic session is required')
    started = time.monotonic()
    members, stable = [], False
    while time.monotonic() - started < timeout:
        try:
            members, stable = _members(leader)
        except OSError:
            members, stable = [], False
        if stable and not members:
            return {'verified': True, 'remaining': [], 'elapsed_seconds': round(time.monotonic() - started, 3)}
        time.sleep(0.02)
    return {'verified': False, 'remaining': members, 'elapsed_seconds': round(time.monotonic() - started, 3)}


if __name__ == '__main__':
    import subprocess
    import sys
    import unittest

    @unittest.skipUnless(sys.platform == 'darwin', 'macOS process inventory')
    class SessionChecks(unittest.TestCase):
        def test_child_in_another_group_outlives_parent(self):
            ready_r, ready_w = os.pipe()
            release_r, release_w = os.pipe()
            actor = """import os,sys
if os.fork()==0:
 os.setpgrp()
 for fd in (0,1,2):os.close(fd)
 os.write(int(sys.argv[1]),str(os.getpid()).encode()+b'\\n')
 os.read(int(sys.argv[2]),1)
 os._exit(0)
os._exit(0)
"""
            process = subprocess.Popen([sys.executable, '-c', actor, str(ready_w), str(release_r)],
                                       pass_fds=(ready_w, release_r), stdin=subprocess.DEVNULL,
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
            os.close(ready_w)
            os.close(release_r)
            try:
                child = int(os.read(ready_r, 32))
                self.assertEqual(process.wait(timeout=3), 0)
                self.assertNotEqual(os.getpgid(child), process.pid)
                observation = wait_owned_session_exit(process.pid, 0.05)
                self.assertFalse(observation['verified'])
                self.assertIn(child, observation['remaining'])
                os.write(release_w, b'x')
                self.assertTrue(wait_owned_session_exit(process.pid)['verified'])
            finally:
                os.close(ready_r)
                os.close(release_w)

        def test_own_or_invalid_session_rejected(self):
            for value in (0, 1, os.getpid(), os.getsid(0)):
                with self.assertRaises(ValueError):
                    wait_owned_session_exit(value)

    unittest.main()
