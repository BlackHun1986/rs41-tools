#!/usr/bin/env python3
"""Headless Chrome 스크린샷 (DevTools Protocol). --screenshot 플래그가 멈추는 환경용."""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import select
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request


def _recv_all(sock: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise EOFError("websocket closed")
        buf.extend(chunk)
    return bytes(buf)


def ws_connect(ws_url: str, timeout: float = 10.0) -> socket.socket:
    u = urllib.parse.urlparse(ws_url)
    host = u.hostname or "127.0.0.1"
    port = u.port or (443 if u.scheme == "wss" else 80)
    path = u.path or "/"
    if u.query:
        path += "?" + u.query
    sock = socket.create_connection((host, port), timeout=timeout)
    key = base64.b64encode(os.urandom(16)).decode("ascii")
    req = (
        f"GET {path} HTTP/1.1\r\n"
        f"Host: {host}:{port}\r\n"
        f"Upgrade: websocket\r\n"
        f"Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        f"Sec-WebSocket-Version: 13\r\n"
        f"Origin: http://{host}:{port}\r\n"
        f"\r\n"
    )
    sock.sendall(req.encode("ascii"))
    header = b""
    while b"\r\n\r\n" not in header:
        chunk = sock.recv(4096)
        if not chunk:
            raise EOFError("no websocket handshake")
        header += chunk
    if b" 101 " not in header.split(b"\r\n", 1)[0]:
        raise RuntimeError("websocket handshake failed: " + header.split(b"\r\n", 1)[0].decode("latin1"))
    leftover = header.split(b"\r\n\r\n", 1)[1]
    sock.settimeout(timeout)
    # stash leftover by wrapping? leftover should be empty after handshake
    if leftover:
        raise RuntimeError("unexpected leftover after handshake")
    return sock


def ws_send(sock: socket.socket, text: str) -> None:
    payload = text.encode("utf-8")
    mask = os.urandom(4)
    n = len(payload)
    hdr = bytearray()
    hdr.append(0x81)  # text, fin
    if n < 126:
        hdr.append(0x80 | n)
    elif n < 65536:
        hdr.append(0x80 | 126)
        hdr.extend(n.to_bytes(2, "big"))
    else:
        hdr.append(0x80 | 127)
        hdr.extend(n.to_bytes(8, "big"))
    hdr.extend(mask)
    masked = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
    sock.sendall(hdr + masked)


def ws_recv(sock: socket.socket) -> str:
    data = bytearray()
    while True:
        hdr = _recv_all(sock, 2)
        b1, b2 = hdr[0], hdr[1]
        fin = b1 & 0x80
        opcode = b1 & 0x0F
        masked = b2 & 0x80
        n = b2 & 0x7F
        if n == 126:
            n = int.from_bytes(_recv_all(sock, 2), "big")
        elif n == 127:
            n = int.from_bytes(_recv_all(sock, 8), "big")
        mask = _recv_all(sock, 4) if masked else b""
        payload = _recv_all(sock, n)
        if masked:
            payload = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
        if opcode == 0x8:  # close
            raise EOFError("websocket close")
        if opcode == 0x9:  # ping
            # pong
            sock.sendall(bytes([0x8A, len(payload)]) + payload)  # unmasked pong may be rejected; send masked
            continue
        if opcode in (0x1, 0x2, 0x0):
            data.extend(payload)
            if fin:
                return data.decode("utf-8")
        # ignore pong / others


class Cdp:
    def __init__(self, sock: socket.socket):
        self.sock = sock
        self._id = 0

    def call(self, method: str, params: dict | None = None, timeout: float = 20.0) -> dict:
        self._id += 1
        mid = self._id
        msg = {"id": mid, "method": method}
        if params:
            msg["params"] = params
        ws_send(self.sock, json.dumps(msg, separators=(",", ":")))
        deadline = time.time() + timeout
        while True:
            remain = deadline - time.time()
            if remain <= 0:
                raise TimeoutError(f"CDP timeout waiting for {method}")
            self.sock.settimeout(remain)
            ev = json.loads(ws_recv(self.sock))
            if ev.get("id") == mid:
                if "error" in ev:
                    raise RuntimeError(f"{method}: {ev['error']}")
                return ev.get("result") or {}

    def wait_event(self, name: str, timeout: float = 15.0) -> dict:
        deadline = time.time() + timeout
        while True:
            remain = deadline - time.time()
            if remain <= 0:
                raise TimeoutError(f"CDP event timeout: {name}")
            self.sock.settimeout(remain)
            ev = json.loads(ws_recv(self.sock))
            if ev.get("method") == name:
                return ev.get("params") or {}


def http_json(url: str, timeout: float = 5.0):
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return json.loads(r.read().decode("utf-8"))


def wait_port(url: str, seconds: float = 10.0):
    deadline = time.time() + seconds
    last = None
    while time.time() < deadline:
        try:
            return http_json(url)
        except Exception as e:
            last = e
            time.sleep(0.15)
    raise RuntimeError(f"Chrome DevTools not ready: {last}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("url")
    ap.add_argument("-o", "--output", required=True)
    ap.add_argument("--width", type=int, default=1400)
    ap.add_argument("--height", type=int, default=1100)
    ap.add_argument("--chrome", default=os.environ.get("CHROME", "google-chrome-stable"))
    ap.add_argument("--wait-ms", type=int, default=1500, help="navigate 이후 추가 대기(캔버스 그리기)")
    ap.add_argument("--selector", help="이 CSS 선택기 요소만 잘라 캡처 (예: #xdata-charts)")
    ap.add_argument("--pad", type=int, default=16, help="선택기 캡처 여백(px)")
    args = ap.parse_args()

    port = 19222
    profile = args.output + ".chrome-profile"
    os.makedirs(os.path.dirname(os.path.abspath(args.output)) or ".", exist_ok=True)
    cmd = [
        args.chrome,
        "--headless=new",
        "--no-sandbox",
        "--disable-gpu",
        "--disable-dev-shm-usage",
        "--disable-extensions",
        "--disable-background-networking",
        "--remote-debugging-port=%d" % port,
        "--remote-allow-origins=*",
        "--user-data-dir=" + profile,
        "about:blank",
    ]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        wait_port(f"http://127.0.0.1:{port}/json/version")
        # prefer a fresh tab
        new_url = f"http://127.0.0.1:{port}/json/new?{urllib.parse.quote(args.url, safe='')}"
        try:
            tab = http_json(new_url)
        except Exception:
            tabs = http_json(f"http://127.0.0.1:{port}/json/list")
            tab = next((t for t in tabs if t.get("type") == "page" and t.get("webSocketDebuggerUrl")), None)
            if not tab:
                raise RuntimeError("no Chrome tab")
        ws_url = tab["webSocketDebuggerUrl"]
        sock = ws_connect(ws_url)
        cdp = Cdp(sock)
        cdp.call("Page.enable")
        cdp.call(
            "Emulation.setDeviceMetricsOverride",
            {
                "width": args.width,
                "height": args.height,
                "deviceScaleFactor": 1,
                "mobile": False,
            },
        )
        cdp.call("Page.navigate", {"url": args.url})
        try:
            cdp.wait_event("Page.loadEventFired", timeout=12)
        except TimeoutError:
            pass
        time.sleep(max(args.wait_ms, 0) / 1000.0)
        clip = None
        if args.selector:
            cdp.call("DOM.enable")
            js = (
                "(() => { const el = document.querySelector(%s); if (!el) return null; "
                "el.scrollIntoView({block:'start', inline:'nearest'}); "
                "const r = el.getBoundingClientRect(); "
                "return {x:r.x,y:r.y,width:r.width,height:r.height,dpr:window.devicePixelRatio||1}; })()"
                % (json.dumps(args.selector),)
            )
            time.sleep(0.25)
            ev = cdp.call("Runtime.evaluate", {"expression": js, "returnByValue": True})
            box = (ev.get("result") or {}).get("value")
            if not box or not box.get("width"):
                raise RuntimeError("selector not found or has no size: " + args.selector)
            # grow viewport if the section is taller than the window
            need_h = int(box["y"] + box["height"] + args.pad * 2 + 40)
            need_w = int(max(args.width, box["x"] + box["width"] + args.pad * 2))
            if need_h > args.height or need_w > args.width:
                cdp.call(
                    "Emulation.setDeviceMetricsOverride",
                    {
                        "width": max(args.width, need_w),
                        "height": max(args.height, need_h),
                        "deviceScaleFactor": 1,
                        "mobile": False,
                    },
                )
                time.sleep(0.35)
                ev = cdp.call("Runtime.evaluate", {"expression": js, "returnByValue": True})
                box = (ev.get("result") or {}).get("value") or box
            clip = {
                "x": max(0, box["x"] - args.pad),
                "y": max(0, box["y"] - args.pad),
                "width": box["width"] + args.pad * 2,
                "height": box["height"] + args.pad * 2,
                "scale": 1,
            }
        params = {"format": "png", "fromSurface": True}
        if clip:
            params["clip"] = clip
            params["captureBeyondViewport"] = True
        result = cdp.call("Page.captureScreenshot", params, timeout=20)
        data = base64.b64decode(result["data"])
        if len(data) < 100 or data[:8] != b"\x89PNG\r\n\x1a\n":
            raise RuntimeError("invalid PNG from Chrome")
        with open(args.output, "wb") as f:
            f.write(data)
        print("wrote", args.output, "bytes", len(data))
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
    return 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as e:
        print("cdp_screenshot:", e, file=sys.stderr)
        sys.exit(1)
