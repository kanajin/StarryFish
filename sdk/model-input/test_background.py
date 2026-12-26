"""Synthetic local peer. No browser, desktop capture or real user data."""
import base64
import io
import os
from pathlib import Path
import socket
import sys
import tempfile
import threading
import unittest

from PIL import Image
import starryfish_background as sdk


def png(size, color):
    output = io.BytesIO()
    Image.new("RGB", size, color).save(output, "PNG")
    return base64.b64encode(output.getvalue())


@unittest.skipIf(os.name == "nt", "Unix transport only")
class TestBackground(unittest.TestCase):
    def test_one_shot(self):
        game_png = png((950, 1982), "red")
        helper_png = png((570, 1922), "blue")
        frame = b"41\n" + game_png + b"\n" + helper_png
        commands = []
        with tempfile.TemporaryDirectory(dir="/private/tmp" if sys.platform == "darwin" else "/tmp",
                                         prefix=f"sf-model-{os.geteuid()}-{os.getpid()}-") as root:
            port = Path(root, "port")
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as server:
                server.bind(str(port))
                port.chmod(0o600)
                server.listen()
                server.settimeout(3)

                def serve():
                    for _ in range(6):
                        client, _ = server.accept()
                        with client:
                            request = client.makefile("rb").readline(97).strip()
                            commands.append(request)
                            client.sendall(frame if request == b"FRAME" else b"OK")

                worker = threading.Thread(target=serve, daemon=True)
                worker.start()
                # Python's TemporaryDirectory suffix has eight characters.
                from unittest.mock import patch
                with patch.object(Path, "glob", return_value=[port]):
                    game = sdk.BackgroundGame(os.getpid())
                image = game.capture()
                self.assertEqual((image.size, image.mode), ((1504, 1980), "RGB"))
                self.assertEqual(image.getpixel((1, 2)), (255, 0, 0))
                self.assertEqual(image.getpixel((853, 1979)), (255, 0, 0))
                self.assertEqual(image.getpixel((854, 1979)), (0, 0, 0))
                self.assertEqual(image.getpixel((863, 62)), (0, 0, 255))
                game.gesture((10, 20), 123)
                self.assertRaises(RuntimeError, game.click, (1, 2))
                game.capture()
                self.assertRaises(RuntimeError, game.click, (863, 62))
                game.capture()
                game.refresh()
                game.close()
                self.assertRaises(RuntimeError, game.capture)
                worker.join(4)
                self.assertEqual(commands, [b"READY", b"FRAME", b"GESTURE 41 10 20 123",
                                            b"FRAME", b"FRAME", b"REFRESH 41"])
        self.assertRaises(RuntimeError, sdk._canvas, png((50, 50), "red"), helper_png)


if __name__ == "__main__":
    unittest.main()
