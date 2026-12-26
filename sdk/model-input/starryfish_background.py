"""Use StarryFish model input v2 on Windows or an enabled macOS browser."""
import os
import time

from PIL import Image

SIZE = (1504, 1980)

if os.name == "nt":
    import ctypes as ct
    from ctypes import wintypes as wt
    import mmap
    import secrets
    import struct



    user32 = ct.WinDLL("user32", use_last_error=True)
    user32.RegisterWindowMessageW.argtypes = [wt.LPCWSTR]
    MESSAGE = user32.RegisterWindowMessageW("StarryFish.ModelInput.v2")
    user32.SendMessageTimeoutW.argtypes = [
        wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM, wt.UINT, wt.UINT, ct.POINTER(ct.c_size_t)
    ]
    user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ct.POINTER(wt.DWORD)]
    user32.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ct.c_int]
    HEADER = 16


    def send(hwnd, command, payload=0):
        result = ct.c_size_t()
        if not MESSAGE or not user32.SendMessageTimeoutW(hwnd, MESSAGE, command, payload, 0x22, 1000, ct.byref(result)):
            raise RuntimeError(f"Cannot reach StarryFish model input (Windows error {ct.get_last_error()})")
        return ct.c_ssize_t(result.value).value


    def enabled_window():
        candidates = []
        callback = ct.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

        @callback
        def collect(hwnd, _):
            name = ct.create_unicode_buffer(96)
            if user32.GetClassNameW(hwnd, name, len(name)) and name.value == "GbrowserWebView2Candidate":
                candidates.append(hwnd)
            return True

        if not user32.EnumWindows(collect, 0):
            raise ct.WinError(ct.get_last_error())
        ready = []
        for hwnd in candidates:
            try:
                if send(hwnd, 0) > 0:
                    ready.append(hwnd)
            except RuntimeError:
                continue
        if len(ready) != 1:
            raise RuntimeError("在一个 StarryFish 窗口中打开主游戏页、停靠太郎面板，并启用「允许模型后台操作主游戏窗」。")
        return ready[0]


    class BackgroundGame:
        def __init__(self, hwnd=None):
            if ct.sizeof(ct.c_void_p) != 8:
                raise RuntimeError("StarryFish model input requires 64-bit Python")
            self.hwnd = hwnd if hwnd is not None else enabled_window()
            self.epoch = 0
            self.ready()
            pid = wt.DWORD()
            if not user32.GetWindowThreadProcessId(self.hwnd, ct.byref(pid)):
                raise ct.WinError(ct.get_last_error())
            self.cookie = secrets.randbits(32)
            name = f"Local\\StarryFish.ModelFrame.v2.{pid.value}.{self.cookie}"
            self.memory = mmap.mmap(-1, HEADER + SIZE[0] * SIZE[1] * 4, tagname=name)
            self.failed = False

        def ready(self):
            epoch = send(self.hwnd, 0)
            if epoch <= 0:
                raise RuntimeError("StarryFish model view unavailable. Restore the window and check the game and Tarou tabs.")
            return epoch

        def capture(self):
            self.epoch = 0
            if self.failed:
                raise RuntimeError("Background capture session has ended")
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                epoch = self.ready()
                struct.pack_into("<i", self.memory, 0, 0)
                if send(self.hwnd, 2004, epoch << 32 | self.cookie) != 1:
                    if self.ready() != epoch:
                        continue
                    raise RuntimeError("StarryFish rejected the renderer capture")
                while time.monotonic() < deadline:
                    state, = struct.unpack_from("<i", self.memory)
                    if state:
                        break
                    time.sleep(.005)
                state, error, plane, dimensions = struct.unpack_from("<4I", self.memory)
                if state == 1 and self.ready() == epoch:
                    self.epoch = epoch
                    return Image.frombytes("RGB", SIZE, self.memory[HEADER:], "raw", "BGRX")
                # A navigation can invalidate an outstanding read. Retry only a
                # completed read, never reuse memory still owned by the renderer.
                if state and (error == 0x80004004 or self.ready() != epoch):
                    time.sleep(.025)
                    continue
                break
            self.failed = True
            _, error, plane, dimensions = struct.unpack_from("<4I", self.memory)
            raise RuntimeError(f"Browser frame failed (HRESULT 0x{error:08x}, view {plane}, "
                               f"renderer {dimensions & 65535} × {dimensions >> 16})")

        def gesture(self, xy, ms):
            x, y = (int(v) for v in xy)
            ms = int(ms)
            if not self.epoch or not (0 <= x < SIZE[0] and 0 <= y < SIZE[1] and 0 <= ms <= 2000):
                raise RuntimeError("Invalid game gesture or missing observation")
            started = time.monotonic()
            payload = self.epoch << 32 | y << 16 | x
            self.epoch = 0
            request = send(self.hwnd, 3 + ms, payload)
            if request <= 0:
                raise RuntimeError("StarryFish rejected the model gesture")
            while time.monotonic() - started < ms / 1000 + 3:
                state = send(self.hwnd, 1, request)
                if state == 1:
                    return round((time.monotonic() - started) * 1000)
                if state != 0:
                    break
                time.sleep(.01)
            raise RuntimeError("Model gesture did not complete")

        def click(self, xy):
            self.gesture(xy, 0)

        def refresh(self):
            epoch, self.epoch = self.epoch, 0
            if not epoch or send(self.hwnd, 2, epoch << 32) != 1:
                raise RuntimeError("StarryFish rejected the model refresh")

        def close(self):
            self.memory.close()

else:
    import base64
    import io
    from pathlib import Path
    import socket
    import stat
    import sys

    def _private(path, directory):
        info = path.lstat()
        kind = stat.S_ISDIR if directory else stat.S_ISSOCK
        mode = 0o700 if directory else 0o600
        return kind(info.st_mode) and info.st_uid == os.geteuid() and stat.S_IMODE(info.st_mode) == mode

    def _canvas(game, tarou):
        image = Image.new("RGB", SIZE)
        for encoded, (width, height), crop, dest in (
            (game, (949, 1981), (96, 0, 949, 1978), (1, 2)),
            (tarou, (570, 1921), (0, 0, 570, 1918), (863, 62)),
        ):
            with Image.open(io.BytesIO(base64.b64decode(encoded, validate=True)), formats=["PNG"]) as pane:
                # The renderer rounds a fractional device pixel at the far edges.
                if not (width <= pane.width <= width + 2 and height <= pane.height <= height + 2):
                    raise RuntimeError("Unexpected model viewport")
                image.paste(pane.crop(crop).convert("RGB"), dest)
        return image

    class BackgroundGame:
        """Pass the browser PID as hwnd to select a specific enabled instance."""

        def __init__(self, hwnd=None):
            base = Path("/private/tmp" if sys.platform == "darwin" else "/tmp")
            pid = "*" if hwnd is None else str(int(hwnd))
            self.epoch, self.path = 0, None
            matches = []
            for path in base.glob(f"sf-model-{os.geteuid()}-{pid}-??????/port"):
                self.path = path
                try:
                    self.ready()
                except (OSError, RuntimeError):
                    continue
                matches.append(path)
            if len(matches) != 1:
                raise RuntimeError("Enable one StarryFish model view or specify its browser PID")
            self.path = matches[0]

        def _request(self, command):
            path = self.path
            if not path or not _private(path.parent, True) or not _private(path, False):
                raise RuntimeError("Model session closed or unsafe")
            deadline = time.monotonic() + 8
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as peer:
                peer.settimeout(2)
                peer.connect(str(path))
                peer.sendall(command.encode("ascii") + b"\n")
                response = bytearray()
                while len(response) <= 24 * 1024 * 1024:
                    remaining = deadline - time.monotonic()
                    if remaining <= 0:
                        break
                    peer.settimeout(remaining)
                    chunk = peer.recv(131072)
                    if not chunk:
                        if not response or response == b"ERROR":
                            raise RuntimeError("StarryFish rejected the model request")
                        return bytes(response)
                    response.extend(chunk)
            raise RuntimeError("Model response timed out or exceeded the size limit")

        def ready(self):
            for _ in range(30):
                if self._request("READY") == b"OK":
                    return 1
                time.sleep(.025)
            raise RuntimeError("Model viewport is not ready")

        def capture(self):
            self.epoch = 0
            reply = self._request("FRAME").split(b"\n")
            if len(reply) != 3 or not reply[0].isdigit() or not 1 <= len(reply[0]) <= 20:
                raise RuntimeError("Invalid model frame")
            image = _canvas(reply[1], reply[2])
            self.epoch = int(reply[0])
            return image

        def gesture(self, xy, ms):
            x, y = (int(v) for v in xy)
            ms = int(ms)
            epoch, self.epoch = self.epoch, 0
            if not epoch or not (1 <= x <= 853 and 2 <= y <= 1979 and 0 <= ms <= 2000):
                raise RuntimeError("Invalid game gesture or missing observation")
            started = time.monotonic()
            if self._request(f"GESTURE {epoch} {x} {y} {ms}") != b"OK":
                raise RuntimeError("Model gesture did not complete")
            return round((time.monotonic() - started) * 1000)

        def click(self, xy):
            self.gesture(xy, 0)

        def refresh(self):
            epoch, self.epoch = self.epoch, 0
            if not epoch or self._request(f"REFRESH {epoch}") != b"OK":
                raise RuntimeError("StarryFish rejected the model refresh")

        def close(self):
            self.epoch, self.path = 0, None


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="Save one native standard frame from the enabled StarryFish window")
    parser.add_argument("png", help="Output PNG file")
    args = parser.parse_args()
    game = BackgroundGame()
    try:
        game.capture().save(args.png, format="PNG")
    finally:
        game.close()
