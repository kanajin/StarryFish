"""Fixed loopback fixture, not a general WebSocket server.
Wire format: https://www.rfc-editor.org/rfc/rfc6455.html#section-5.2
"""
import base64
import hashlib
import json
import struct


def serve(handler):
    key = handler.headers.get('Sec-WebSocket-Key', '').strip()
    try:
        valid = len(base64.b64decode(key, validate=True)) == 16
    except ValueError:
        valid = False
    if (not valid or handler.server.is_proxy or handler.headers.get('Upgrade', '').lower() != 'websocket'
            or handler.headers.get('Sec-WebSocket-Version') != '13'):
        handler.send_error(400)
        return
    handler.connection.settimeout(3)
    handler.protocol_version = 'HTTP/1.1'
    handler.close_connection = True
    handler.send_response(101)
    handler.send_header('Upgrade', 'websocket')
    handler.send_header('Connection', 'Upgrade')
    accept = base64.b64encode(hashlib.sha1((key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode('ascii')).digest()).decode('ascii')
    handler.send_header('Sec-WebSocket-Accept', accept)
    handler.send_header('Set-Cookie', 'ws_fixture=synthetic-secret; HttpOnly; SameSite=Strict')
    handler.end_headers()

    def read(size):
        value = handler.rfile.read(size)
        if len(value) != size:
            raise ConnectionError('short synthetic frame')
        return value

    def receive():
        head, length = read(2)
        if head & 0x70 or not head & 0x80 or not length & 0x80:
            raise ValueError('fixture requires final, masked, uncompressed frames')
        length &= 0x7f
        if length == 126:
            length = struct.unpack('!H', read(2))[0]
        elif length == 127:
            raise ValueError('fixture frame exceeds limit')
        if length > 1024:
            raise ValueError('fixture frame exceeds limit')
        mask = read(4)
        value = read(length)
        return head & 0xf, bytes(byte ^ mask[index % 4] for index, byte in enumerate(value))

    def send(opcode, payload):
        if len(payload) > 125:
            raise ValueError('fixed response exceeds fixture limit')
        handler.wfile.write(bytes([0x80 | opcode, len(payload)]) + payload)
        handler.wfile.flush()

    try:
        opcode, payload = receive()
        if opcode != 1 or json.loads(payload) != {'skill_cd': 2, 'token': 'synthetic-secret'}:
            raise ValueError('unexpected synthetic text frame')
        handler.server.routes.append('/ws-client-text')
        opcode, payload = receive()
        if opcode != 2 or payload != bytes([1, 2, 3]):
            raise ValueError('unexpected synthetic binary frame')
        handler.server.routes.append('/ws-client-binary')
        send(1, b'{"skill_cd":8,"token":"synthetic-secret"}')
        send(1, b'42["battle",{"abilities":[{"cd":6}],"session":"synthetic-secret"}]')
        send(2, b'synthetic-binary-secret')
        send(1, b'synthetic-opaque-secret')
        send(8, struct.pack('!H', 1000))
        opcode, payload = receive()
        if opcode == 8 and payload[:2] == struct.pack('!H', 1000):
            handler.server.routes.append('/ws-closed')
    except (OSError, ValueError, ConnectionError):
        handler.server.routes.append('/ws-fixture-failed')
