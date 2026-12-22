"""Shared Chromium DevTools transport, page evaluation and screenshot utilities."""

import base64
import hashlib
import json
import os
import shutil
import socket
import struct
import tempfile
import zlib
from contextlib import contextmanager
from pathlib import Path
from urllib.parse import urlparse


class DevToolsSocket:
    def __init__(self, url: str):
        parsed = urlparse(url)
        self.socket = socket.create_connection((parsed.hostname, parsed.port), timeout=5)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        path = parsed.path or "/"
        if parsed.query:
            path += f"?{parsed.query}"
        request = (
            f"GET {path} HTTP/1.1\r\n"
            f"Host: {parsed.hostname}:{parsed.port}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n"
        )
        self.socket.sendall(request.encode("ascii"))
        response = self._receive_until(b"\r\n\r\n")
        expected = base64.b64encode(hashlib.sha1(
            (key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode("ascii")
        ).digest())
        if not response.startswith(b"HTTP/1.1 101") or expected not in response:
            raise RuntimeError(f"DevTools WebSocket handshake failed: {response!r}")
        self.next_id = 1
        self.events: list[dict] = []

    def _receive_exactly(self, size: int) -> bytes:
        chunks = bytearray()
        while len(chunks) < size:
            chunk = self.socket.recv(size - len(chunks))
            if not chunk:
                raise RuntimeError("DevTools WebSocket closed unexpectedly")
            chunks.extend(chunk)
        return bytes(chunks)

    def _receive_until(self, marker: bytes) -> bytes:
        data = bytearray()
        while marker not in data:
            chunk = self.socket.recv(4096)
            if not chunk:
                raise RuntimeError("DevTools WebSocket closed during handshake")
            data.extend(chunk)
        return bytes(data)

    def _send_frame(self, opcode: int, payload: bytes) -> None:
        mask = os.urandom(4)
        size = len(payload)
        header = bytearray([0x80 | opcode])
        if size < 126:
            header.append(0x80 | size)
        elif size <= 0xFFFF:
            header.append(0x80 | 126)
            header.extend(struct.pack("!H", size))
        else:
            header.append(0x80 | 127)
            header.extend(struct.pack("!Q", size))
        header.extend(mask)
        header.extend(byte ^ mask[index % 4] for index, byte in enumerate(payload))
        self.socket.sendall(header)

    def _receive_json(self) -> dict:
        while True:
            first, second = self._receive_exactly(2)
            opcode = first & 0x0F
            size = second & 0x7F
            if size == 126:
                size = struct.unpack("!H", self._receive_exactly(2))[0]
            elif size == 127:
                size = struct.unpack("!Q", self._receive_exactly(8))[0]
            masked = bool(second & 0x80)
            mask = self._receive_exactly(4) if masked else b""
            payload = self._receive_exactly(size)
            if masked:
                payload = bytes(
                    byte ^ mask[index % 4] for index, byte in enumerate(payload)
                )
            if opcode == 0x8:
                raise RuntimeError("DevTools WebSocket sent a close frame")
            if opcode == 0x9:
                self._send_frame(0xA, payload)
                continue
            if opcode == 0x1:
                return json.loads(payload.decode("utf-8"))

    def call(self, method: str, params: dict | None = None) -> dict:
        message_id = self.next_id
        self.next_id += 1
        message = {"id": message_id, "method": method}
        if params is not None:
            message["params"] = params
        self._send_frame(0x1, json.dumps(message).encode("utf-8"))
        while True:
            response = self._receive_json()
            if response.get("id") != message_id:
                self.events.append(response)
                continue
            if "error" in response:
                raise RuntimeError(f"DevTools {method} failed: {response['error']}")
            result = response.get("result", {})
            if method == "Page.navigate" and result.get("errorText"):
                raise RuntimeError(f"Cannot open {params['url']}: {result['errorText']}")
            return result

    def close(self) -> None:
        try:
            self._send_frame(0x8, b"")
        finally:
            self.socket.close()


def decode_png(content: bytes) -> tuple[int, int, int, list[bytearray]]:
    if not content.startswith(b"\x89PNG\r\n\x1a\n"):
        raise RuntimeError("DevTools canvas screenshot is not a PNG")
    offset = 8
    width = height = color_type = bit_depth = interlace = 0
    compressed = bytearray()
    while offset + 12 <= len(content):
        size = struct.unpack("!I", content[offset:offset + 4])[0]
        kind = content[offset + 4:offset + 8]
        payload = content[offset + 8:offset + 8 + size]
        offset += 12 + size
        if kind == b"IHDR":
            width, height, bit_depth, color_type, _compression, _filter, interlace = struct.unpack(
                "!IIBBBBB", payload
            )
        elif kind == b"IDAT":
            compressed.extend(payload)
        elif kind == b"IEND":
            break
    channels = {2: 3, 6: 4}.get(color_type)
    if bit_depth != 8 or channels is None or interlace != 0:
        raise RuntimeError(
            f"unsupported screenshot PNG layout: depth={bit_depth} color={color_type} interlace={interlace}"
        )
    raw = zlib.decompress(compressed)
    stride = width * channels
    previous = bytearray(stride)
    rows: list[bytearray] = []
    cursor = 0
    for _row in range(height):
        filter_type = raw[cursor]
        cursor += 1
        scanline = bytearray(raw[cursor:cursor + stride])
        cursor += stride
        for index in range(stride):
            left = scanline[index - channels] if index >= channels else 0
            up = previous[index]
            upper_left = previous[index - channels] if index >= channels else 0
            if filter_type == 1:
                scanline[index] = (scanline[index] + left) & 0xFF
            elif filter_type == 2:
                scanline[index] = (scanline[index] + up) & 0xFF
            elif filter_type == 3:
                scanline[index] = (scanline[index] + ((left + up) // 2)) & 0xFF
            elif filter_type == 4:
                estimate = left + up - upper_left
                distances = (abs(estimate - left), abs(estimate - up), abs(estimate - upper_left))
                predictor = (left, up, upper_left)[distances.index(min(distances))]
                scanline[index] = (scanline[index] + predictor) & 0xFF
            elif filter_type != 0:
                raise RuntimeError(f"unsupported PNG filter {filter_type}")
        rows.append(scanline)
        previous = scanline
    return width, height, channels, rows


def analyze_png(
    content: bytes,
    probes: dict[str, tuple[int, int]] | None = None,
) -> dict:
    width, height, channels, rows = decode_png(content)
    bright_pixels = 0
    colors: set[tuple[int, int, int]] = set()
    channel_min = [255, 255, 255]
    channel_max = [0, 0, 0]
    pixel_bytes = bytearray()
    for row in rows:
        pixel_bytes.extend(row)
        for offset in range(0, len(row), channels):
            red, green, blue = row[offset:offset + 3]
            if max(red, green, blue) > 120:
                bright_pixels += 1
            for index, value in enumerate((red, green, blue)):
                channel_min[index] = min(channel_min[index], value)
                channel_max[index] = max(channel_max[index], value)
            colors.add((red >> 4, green >> 4, blue >> 4))
    metrics = {
        "width": width,
        "height": height,
        "bright_pixels": bright_pixels,
        "quantized_colors": len(colors),
        "channel_min": channel_min,
        "channel_max": channel_max,
        "pixel_sha256": hashlib.sha256(pixel_bytes).hexdigest(),
    }
    if probes:
        sampled = {}
        for name, (x, y) in probes.items():
            if x < 0 or y < 0 or x >= width or y >= height:
                raise RuntimeError(f"PNG probe {name} is outside {width}x{height}: {(x, y)}")
            offset = x * channels
            sampled[name] = list(rows[y][offset:offset + 3])
        metrics["probes"] = sampled
    return metrics


def console_diagnostics(devtools: DevToolsSocket) -> list[str]:
    messages: list[str] = []
    seen: set[str] = set()
    for event in devtools.events:
        if event.get("method") != "Runtime.consoleAPICalled":
            continue
        args = event.get("params", {}).get("args", [])
        text = " ".join(str(arg.get("value", arg.get("description", ""))) for arg in args)
        if text and text not in seen:
            seen.add(text)
            messages.append(text)
    return messages[-100:]


def evaluate(devtools: DevToolsSocket, expression: str):
    response = devtools.call("Runtime.evaluate", {
        "expression": expression, "returnByValue": True, "awaitPromise": True,
    })
    if "exceptionDetails" in response:
        details = response["exceptionDetails"]
        description = details.get("exception", {}).get("description") or details["text"]
        raise RuntimeError(f"Page script failed: {description}")
    return response["result"].get("value")


def chart_screenshot(devtools: DevToolsSocket, width_fraction: float = 1.0, *, selector: str = "canvas") -> tuple[dict, bytes]:
    # Synchronize with a scheduled chart redraw and Chromium's compositor.
    evaluate(devtools, "new Promise(done => requestAnimationFrame(() => requestAnimationFrame(() => done(true))))")
    bounds = evaluate(devtools, f"""(() => {{
        const c = document.querySelector({json.dumps(selector)}), r = c.getBoundingClientRect();
        return {{x:r.x, y:r.y, width:r.width, height:r.height, bufferWidth:c.width, bufferHeight:c.height}};
    }})()""")
    screenshot = devtools.call("Page.captureScreenshot", {
        "format": "png",
        "clip": {"x": round(bounds["x"] + bounds["width"] * (1 - width_fraction) / 2),
                 "y": round(bounds["y"]), "width": round(bounds["width"] * width_fraction),
                 "height": round(bounds["height"]), "scale": 1},
        "captureBeyondViewport": True,
    })
    return bounds, base64.b64decode(screenshot["data"])


@contextmanager
def offline_page(devtools: DevToolsSocket, artifact: Path):
    with tempfile.TemporaryDirectory(prefix="termin-offline-") as folder:
        # The delivered file has no sibling JS, Wasm or shader package to load.
        page = Path(folder) / f"Проверка {artifact.name}"
        shutil.copyfile(artifact, page)
        timeout = devtools.socket.gettimeout()
        devtools.socket.settimeout(30)
        devtools.call("Network.enable")
        try:
            devtools.call("Network.setCacheDisabled", {"cacheDisabled": True})
            devtools.call("Network.emulateNetworkConditions", {
                "offline": True, "latency": 0, "downloadThroughput": 0, "uploadThroughput": 0,
            })
            yield page.as_uri()
        finally:
            devtools.call("Network.emulateNetworkConditions", {
                "offline": False, "latency": 0, "downloadThroughput": -1, "uploadThroughput": -1,
            })
            devtools.call("Network.setCacheDisabled", {"cacheDisabled": False})
            devtools.call("Network.disable")
            devtools.socket.settimeout(timeout)
