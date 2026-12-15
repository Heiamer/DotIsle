"""Minimal standard-library client for the DotIsle local HTTP/WebSocket API."""

import base64
import json
import os
import socket
import struct
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path


def default_data_dir():
    appdata = os.environ.get("APPDATA")
    if appdata:
        return Path(appdata) / "DotIsle" / "V3"
    return Path.home() / "AppData" / "Roaming" / "DotIsle" / "V3"


def load_endpoint(data_dir=None):
    directory = Path(data_dir) if data_dir else default_data_dir()
    with open(directory / "api-endpoint.json", "r", encoding="utf-8") as handle:
        info = json.load(handle)
    base = str(info["baseUrl"]).rstrip("/")
    return info, base, str(info["token"])


def request(method, path, body=None, data_dir=None):
    _info, base, token = load_endpoint(data_dir)
    headers = {"Authorization": "Bearer " + token}
    data = None
    if body is not None:
        data = json.dumps(body, ensure_ascii=False).encode("utf-8")
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(base + path, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=10) as response:
            payload = response.read().decode("utf-8")
            return response.status, (json.loads(payload) if payload else None)
    except urllib.error.HTTPError as error:
        payload = error.read().decode("utf-8", "replace")
        try:
            parsed = json.loads(payload)
        except ValueError:
            parsed = {"error": payload}
        return error.code, parsed


class WebSocket:
    """RFC 6455 client that deliberately omits the Origin header.

    DotIsle rejects any request carrying Origin, including WebSocket upgrades.
    Browsers cannot omit Origin, so this example uses a plain TCP socket.
    """

    def __init__(self, data_dir=None):
        _info, base, token = load_endpoint(data_dir)
        parsed = urllib.parse.urlparse(base)
        host = parsed.hostname or "127.0.0.1"
        port = parsed.port or 80
        self.sock = socket.create_connection((host, port), timeout=10)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        handshake = (
            "GET /api/v1/ws HTTP/1.1\r\n"
            f"Host: {host}:{port}\r\n"
            f"Authorization: Bearer {token}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n"
            "\r\n"
        )
        self.sock.sendall(handshake.encode("ascii"))
        response = b""
        while b"\r\n\r\n" not in response:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("connection closed during WebSocket handshake")
            response += chunk
        header, _separator, rest = response.partition(b"\r\n\r\n")
        status_line = header.split(b"\r\n", 1)[0]
        if b" 101 " not in status_line:
            raise RuntimeError("WebSocket handshake failed: " + status_line.decode("latin1"))
        self.buffer = bytearray(rest)
        self.sock.settimeout(None)

    def _read_exact(self, count):
        while len(self.buffer) < count:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError("WebSocket connection closed")
            self.buffer.extend(chunk)
        data = bytes(self.buffer[:count])
        del self.buffer[:count]
        return data

    def _send_frame(self, opcode, payload=b""):
        mask = os.urandom(4)
        length = len(payload)
        header = bytearray([0x80 | opcode])
        if length < 126:
            header.append(0x80 | length)
        elif length < 65536:
            header.append(0x80 | 126)
            header.extend(struct.pack("!H", length))
        else:
            header.append(0x80 | 127)
            header.extend(struct.pack("!Q", length))
        header.extend(mask)
        masked = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
        self.sock.sendall(bytes(header) + masked)

    def recv(self):
        fragments = bytearray()
        while True:
            first, second = self._read_exact(2)
            finished = bool(first & 0x80)
            opcode = first & 0x0F
            masked = bool(second & 0x80)
            length = second & 0x7F
            if length == 126:
                length = struct.unpack("!H", self._read_exact(2))[0]
            elif length == 127:
                length = struct.unpack("!Q", self._read_exact(8))[0]
            mask = self._read_exact(4) if masked else None
            payload = self._read_exact(length)
            if mask:
                payload = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
            if opcode == 0x8:
                raise EOFError("WebSocket closed by server")
            if opcode == 0x9:
                self._send_frame(0xA, payload)
                continue
            if opcode in (0x0, 0x1, 0x2):
                fragments.extend(payload)
                if finished:
                    return fragments.decode("utf-8")

    def close(self):
        try:
            self._send_frame(0x8)
        except OSError:
            pass
        self.sock.close()
