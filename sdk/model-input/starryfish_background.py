"""Receive the v2 browser-rendered canvas and send window-local practice inputs."""
import ctypes as ct
from ctypes import wintypes as wt
import mmap
import secrets
import struct
import time

from PIL import Image


user32 = ct.WinDLL("user32", use_last_error=True)
user32.RegisterWindowMessageW.argtypes = [wt.LPCWSTR]
MESSAGE = user32.RegisterWindowMessageW("StarryFish.ModelInput.v2")
user32.SendMessageTimeoutW.argtypes = [
    wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM, wt.UINT, wt.UINT, ct.POINTER(ct.c_size_t)
]
user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ct.POINTER(wt.DWORD)]
user32.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ct.c_int]
SIZE = (1504, 1980)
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
