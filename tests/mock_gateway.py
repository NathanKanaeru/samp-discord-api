#!/usr/bin/env python3
"""Mock Discord gateway (WebSocket, RFC 6455) using only the stdlib.

Manual test tool for the gateway state machine in src/WebSocket.cpp:
Hello -> Identify/Resume -> READY/RESUMED -> heartbeat/ACK, plus the
failure scenarios from the network audit (zombie ACK, op 1/7/9, close
codes, malformed payloads). No third-party packages: the `websockets`
library is not available on the dev VM, so the framing layer below is a
minimal RFC 6455 server (text frames, fragmentation reassembly,
ping/pong, close). Client frames must be masked, per RFC; server
frames are sent unmasked.

IMPORTANT limitation (see docs/TESTING.md): the plugin currently
hardcodes gateway.discord.gg (src/Network.cpp) and always speaks TLS
with peer + hostname verification (src/WebSocket.cpp). It therefore
cannot be pointed at this mock yet. This tool is ready for the day a
`discord_gateway_url` config override exists; until then it is
exercised by its own --self-test (raw-socket client) and can serve any
other WebSocket client. --tls-cert/--tls-key exist so a future
wss:// override can be tested with a locally-trusted certificate.

The bot token in Identify/Resume payloads is never logged; only its
presence/length is printed.

Examples:
    python3 tests/mock_gateway.py --scenario normal
    python3 tests/mock_gateway.py --scenario zombie --heartbeat-interval-ms 2000
    python3 tests/mock_gateway.py --scenario close --close-code 4004
    python3 tests/mock_gateway.py --self-test
"""

import argparse
import base64
import hashlib
import json
import socket
import ssl
import struct
import sys
import threading
import time

WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

OP_CONTINUATION = 0x0
OP_TEXT = 0x1
OP_BINARY = 0x2
OP_CLOSE = 0x8
OP_PING = 0x9
OP_PONG = 0xA

SCENARIOS = (
    "normal",        # Hello/Identify/READY, ACK every heartbeat, stay open
    "zombie",        # READY, then never ACK: client must close 4000 + resume
    "op1",           # after READY, request an immediate heartbeat (op 1)
    "op7",           # after READY, send Reconnect (op 7)
    "op9-resumable", # after READY, Invalid Session d=true  -> resume
    "op9-fresh",     # after READY, Invalid Session d=false -> fresh identify
    "close",         # after READY, close with --close-code
    "malformed",     # after READY, send non-JSON / wrong-shape payloads
    "message",       # after READY, dispatch a sample MESSAGE_CREATE
    "hello-delay",   # wait --action-delay before Hello (deadline test)
)


def log(msg):
    print("[mock-gateway] %s" % msg, flush=True)


def redact(payload):
    """Copy of a gateway payload safe to print (token removed)."""
    try:
        data = json.loads(payload)
    except (ValueError, TypeError):
        return "<non-JSON %d bytes>" % len(payload)
    if isinstance(data, dict) and isinstance(data.get("d"), dict):
        d = dict(data["d"])
        if "token" in d:
            token = d["token"]
            d["token"] = "<redacted len=%d>" % (
                len(token) if isinstance(token, str) else -1)
        data = dict(data, d=d)
    return json.dumps(data)


class ConnectionClosed(Exception):
    def __init__(self, code=None, reason=""):
        super().__init__("closed code=%s reason=%r" % (code, reason))
        self.code = code
        self.reason = reason


class WebSocketConnection:
    """One RFC 6455 connection over an already-accepted socket."""

    def __init__(self, sock, addr):
        self.sock = sock
        self.addr = addr
        self._buf = b""
        self._frag_opcode = None
        self._frag_parts = []

    # -- HTTP upgrade -------------------------------------------------
    def handshake(self):
        request = b""
        while b"\r\n\r\n" not in request:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionClosed(None, "EOF during handshake")
            request += chunk
            if len(request) > 65536:
                raise ConnectionClosed(None, "handshake too large")
        head, _, rest = request.partition(b"\r\n\r\n")
        self._buf = rest
        lines = head.decode("iso-8859-1").split("\r\n")
        headers = {}
        for line in lines[1:]:
            if ":" in line:
                key, _, value = line.partition(":")
                headers[key.strip().lower()] = value.strip()
        key = headers.get("sec-websocket-key")
        if not key:
            raise ConnectionClosed(None, "missing Sec-WebSocket-Key")
        accept = base64.b64encode(
            hashlib.sha1((key + WS_GUID).encode("ascii")).digest()
        ).decode("ascii")
        response = (
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: %s\r\n"
            "\r\n" % accept
        )
        self.sock.sendall(response.encode("ascii"))
        log("handshake ok from %s:%s path=%s" % (
            self.addr[0], self.addr[1], lines[0].split(" ")[1]
            if len(lines[0].split(" ")) > 1 else "?"))
        return headers

    # -- framing ------------------------------------------------------
    def _recv_exact(self, count):
        while len(self._buf) < count:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise ConnectionClosed(None, "EOF")
            self._buf += chunk
        out, self._buf = self._buf[:count], self._buf[count:]
        return out

    def send_frame(self, opcode, payload=b""):
        if isinstance(payload, str):
            payload = payload.encode("utf-8")
        header = bytearray([0x80 | opcode])
        length = len(payload)
        if length < 126:
            header.append(length)
        elif length <= 0xFFFF:
            header.append(126)
            header += struct.pack(">H", length)
        else:
            header.append(127)
            header += struct.pack(">Q", length)
        self.sock.sendall(bytes(header) + payload)

    def send_text(self, text):
        self.send_frame(OP_TEXT, text)

    def send_json(self, obj):
        text = json.dumps(obj)
        log("send %s" % redact(text))
        self.send_text(text)

    def send_close(self, code, reason=""):
        log("send close code=%d reason=%r" % (code, reason))
        self.send_frame(OP_CLOSE, struct.pack(">H", code) +
                        reason.encode("utf-8"))

    def recv_message(self, timeout=None):
        """Return (opcode, payload bytes) for one complete message.

        Ping is answered with pong inline; a close frame raises
        ConnectionClosed with the peer's code. Raises socket.timeout
        when `timeout` expires with no complete message.
        """
        self.sock.settimeout(timeout)
        while True:
            first, second = self._recv_exact(2)
            fin = bool(first & 0x80)
            opcode = first & 0x0F
            masked = bool(second & 0x80)
            length = second & 0x7F
            if length == 126:
                length = struct.unpack(">H", self._recv_exact(2))[0]
            elif length == 127:
                length = struct.unpack(">Q", self._recv_exact(8))[0]
            mask = self._recv_exact(4) if masked else None
            payload = self._recv_exact(length) if length else b""
            if mask is not None:
                payload = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))

            if opcode == OP_PING:
                self.send_frame(OP_PONG, payload)
                continue
            if opcode == OP_PONG:
                continue
            if opcode == OP_CLOSE:
                code = struct.unpack(">H", payload[:2])[0] \
                    if len(payload) >= 2 else None
                reason = payload[2:].decode("utf-8", "replace") \
                    if len(payload) > 2 else ""
                raise ConnectionClosed(code, reason)
            if opcode == OP_CONTINUATION:
                if self._frag_opcode is None:
                    raise ConnectionClosed(1002, "unexpected continuation")
                self._frag_parts.append(payload)
                if fin:
                    message = b"".join(self._frag_parts)
                    message_opcode = self._frag_opcode
                    self._frag_opcode = None
                    self._frag_parts = []
                    return message_opcode, message
                continue
            # text or binary
            if fin:
                return opcode, payload
            self._frag_opcode = opcode
            self._frag_parts = [payload]


class MockGateway:
    def __init__(self, args):
        self.args = args
        self.seq = 0
        self.session_id = "mock-session-0001"
        self.connection_count = 0

    def next_seq(self):
        self.seq += 1
        return self.seq

    def ready_payload(self):
        return {
            "op": 0,
            "s": self.next_seq(),
            "t": "READY",
            "d": {
                "v": 10,
                "user": {
                    "id": "100000000000000001",
                    "username": "mockbot",
                    "discriminator": "0",
                    "bot": True,
                },
                "guilds": [],
                "session_id": self.session_id,
                "resume_gateway_url": self.args.resume_url,
                "application": {"id": "100000000000000002", "flags": 0},
            },
        }

    def resumed_payload(self):
        return {"op": 0, "s": self.next_seq(), "t": "RESUMED", "d": {}}

    def serve_forever(self):
        listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind((self.args.host, self.args.port))
        listener.listen(5)
        scheme = "wss" if self.args.tls_cert else "ws"
        log("listening on %s://%s:%d scenario=%s heartbeat_interval=%dms"
            % (scheme, self.args.host, self.args.port, self.args.scenario,
               self.args.heartbeat_interval_ms))
        try:
            while True:
                client, addr = listener.accept()
                self.connection_count += 1
                log("connection #%d from %s:%s"
                    % (self.connection_count, addr[0], addr[1]))
                try:
                    if self.args.tls_cert:
                        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                        context.load_cert_chain(self.args.tls_cert,
                                                self.args.tls_key)
                        client = context.wrap_socket(client, server_side=True)
                    self.handle(WebSocketConnection(client, addr))
                except ConnectionClosed as exc:
                    log("connection #%d closed by peer: code=%s reason=%r"
                        % (self.connection_count, exc.code, exc.reason))
                except (OSError, ssl.SSLError) as exc:
                    log("connection #%d error: %s"
                        % (self.connection_count, exc))
                finally:
                    try:
                        client.close()
                    except OSError:
                        pass
                if self.args.once:
                    break
        except KeyboardInterrupt:
            log("interrupted, shutting down")
        finally:
            listener.close()

    def handle(self, conn):
        args = self.args
        conn.handshake()

        if args.scenario == "hello-delay":
            log("delaying Hello by %.1fs (client deadline test)"
                % args.action_delay)
            time.sleep(args.action_delay)
        conn.send_json({"op": 10, "d": {
            "heartbeat_interval": args.heartbeat_interval_ms}})

        # Expect Identify (op 2) or Resume (op 6). Heartbeats may legally
        # arrive first (first heartbeat is jittered), ACK those meanwhile.
        deadline = time.time() + args.auth_timeout
        while True:
            remaining = deadline - time.time()
            if remaining <= 0:
                log("timed out waiting for Identify/Resume")
                conn.send_close(4000, "auth timeout")
                return
            try:
                opcode, payload = conn.recv_message(timeout=remaining)
            except socket.timeout:
                continue
            if opcode != OP_TEXT:
                continue
            text = payload.decode("utf-8", "replace")
            log("recv %s" % redact(text))
            try:
                data = json.loads(text)
            except ValueError:
                log("non-JSON payload from client, ignoring")
                continue
            op = data.get("op")
            if op == 1:
                conn.send_json({"op": 11, "d": None})
                continue
            if op == 2:
                d = data.get("d") or {}
                log("Identify: intents=%s compress=%s token_present=%s"
                    % (d.get("intents"), d.get("compress"),
                       bool(d.get("token"))))
                conn.send_json(self.ready_payload())
                break
            if op == 6:
                d = data.get("d") or {}
                log("Resume: session_id=%r seq=%r token_present=%s"
                    % (d.get("session_id"), d.get("seq"),
                       bool(d.get("token"))))
                conn.send_json(self.resumed_payload())
                break
            log("unexpected opcode %r before auth, ignoring" % (op,))

        self.run_scenario(conn)

    def run_scenario(self, conn):
        args = self.args
        action_at = time.time() + args.action_delay
        action_done = args.scenario in ("normal", "zombie", "hello-delay")
        ack_heartbeats = args.scenario != "zombie"
        if args.scenario == "zombie":
            log("zombie: heartbeat ACKs withheld; client should close "
                "4000 after ~2 intervals and reconnect to resume")

        while True:
            timeout = 0.25
            try:
                opcode, payload = conn.recv_message(timeout=timeout)
            except socket.timeout:
                opcode, payload = None, None
            if opcode == OP_TEXT:
                text = payload.decode("utf-8", "replace")
                log("recv %s" % redact(text))
                try:
                    data = json.loads(text)
                except ValueError:
                    data = {}
                if data.get("op") == 1:
                    if ack_heartbeats:
                        conn.send_json({"op": 11, "d": None})
                    else:
                        log("heartbeat received, ACK withheld (zombie)")

            if not action_done and time.time() >= action_at:
                action_done = True
                if self.perform_action(conn):
                    return  # action closed the connection

    def perform_action(self, conn):
        """Run the scenario action. Returns True if connection is done."""
        args = self.args
        scenario = args.scenario
        if scenario == "op1":
            conn.send_json({"op": 1, "d": None})
            log("op1 sent; expect an immediate client heartbeat")
        elif scenario == "op7":
            conn.send_json({"op": 7, "d": None})
            log("op7 sent; expect close 4000 + reconnect + Resume")
        elif scenario == "op9-resumable":
            conn.send_json({"op": 9, "d": True})
            log("op9 d=true sent; expect reconnect + Resume")
        elif scenario == "op9-fresh":
            conn.send_json({"op": 9, "d": False})
            log("op9 d=false sent; expect 1-5s wait + fresh Identify")
        elif scenario == "close":
            conn.send_close(args.close_code, "mock close")
            log("close %d sent; see docs/TESTING.md for expected "
                "client behaviour" % args.close_code)
            # Drain until the peer closes so its close code is logged.
            try:
                while True:
                    conn.recv_message(timeout=5)
            except (ConnectionClosed, socket.timeout, OSError) as exc:
                log("after close: %s" % exc)
            return True
        elif scenario == "malformed":
            for junk in ("this is not json",
                         "[1,2,3]",
                         '{"op":"zero"}',
                         '{"op":0,"s":null,"t":123,"d":{}}',
                         '{"op":99,"d":{}}'):
                log("send malformed: %s" % junk)
                conn.send_text(junk)
            log("malformed payloads sent; client must stay connected "
                "and keep heartbeating")
        elif scenario == "message":
            conn.send_json({
                "op": 0, "s": self.next_seq(), "t": "MESSAGE_CREATE",
                "d": {
                    "id": "100000000000000010",
                    "channel_id": "100000000000000011",
                    "author": {"id": "100000000000000012",
                               "username": "mockuser",
                               "discriminator": "0"},
                    "content": "hello from mock gateway",
                    "timestamp": "2026-01-01T00:00:00.000000+00:00",
                    "edited_timestamp": None,
                    "tts": False, "mention_everyone": False,
                    "mentions": [], "mention_roles": [],
                    "attachments": [], "embeds": [],
                    "pinned": False, "type": 0,
                }})
        return False


# ----------------------------------------------------------------------
# Self-test: raw-socket WebSocket client against an in-process server.
# Proves the mock itself (handshake, Hello, Identify->READY,
# heartbeat->ACK, close-code scenario) without any plugin or token.
# ----------------------------------------------------------------------

def _client_send_text(sock, text):
    payload = text.encode("utf-8")
    mask = b"\x01\x02\x03\x04"
    header = bytearray([0x81])
    if len(payload) < 126:
        header.append(0x80 | len(payload))
    elif len(payload) <= 0xFFFF:
        header.append(0x80 | 126)
        header += struct.pack(">H", len(payload))
    else:
        header.append(0x80 | 127)
        header += struct.pack(">Q", len(payload))
    masked = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
    sock.sendall(bytes(header) + mask + masked)


def _client_recv(sock, buf):
    def exact(count):
        nonlocal buf
        while len(buf) < count:
            chunk = sock.recv(65536)
            if not chunk:
                raise ConnectionClosed(None, "EOF")
            buf += chunk
        out, buf = buf[:count], buf[count:]
        return out

    first, second = exact(2)
    opcode = first & 0x0F
    length = second & 0x7F
    if length == 126:
        length = struct.unpack(">H", exact(2))[0]
    elif length == 127:
        length = struct.unpack(">Q", exact(8))[0]
    payload = exact(length) if length else b""
    return opcode, payload, buf


def _client_connect(port):
    sock = socket.create_connection(("127.0.0.1", port), timeout=5)
    key = base64.b64encode(b"0123456789abcdef").decode("ascii")
    sock.sendall((
        "GET /?encoding=json&v=10 HTTP/1.1\r\n"
        "Host: 127.0.0.1:%d\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: %s\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "\r\n" % (port, key)).encode("ascii"))
    response = b""
    while b"\r\n\r\n" not in response:
        chunk = sock.recv(4096)
        if not chunk:
            raise ConnectionClosed(None, "EOF in handshake response")
        response += chunk
    head, _, buf = response.partition(b"\r\n\r\n")
    assert b"101" in head.split(b"\r\n")[0], head
    return sock, buf


def _run_server_once(scenario, close_code=4000):
    args = argparse.Namespace(
        host="127.0.0.1", port=0, scenario=scenario,
        heartbeat_interval_ms=2000, action_delay=0.2,
        auth_timeout=5, close_code=close_code,
        resume_url="wss://127.0.0.1:8765", tls_cert=None, tls_key=None,
        once=True)
    gateway = MockGateway(args)
    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    port = listener.getsockname()[1]

    def serve():
        client, addr = listener.accept()
        try:
            gateway.handle(WebSocketConnection(client, addr))
        except (ConnectionClosed, OSError):
            pass
        finally:
            client.close()
            listener.close()

    thread = threading.Thread(target=serve, daemon=True)
    thread.start()
    return port, thread


def self_test():
    failures = []

    def check(name, condition):
        print("[self-test] %s: %s" % ("PASS" if condition else "FAIL", name))
        if not condition:
            failures.append(name)

    # Normal flow: Hello -> Identify -> READY -> heartbeat -> ACK.
    port, thread = _run_server_once("normal")
    sock, buf = _client_connect(port)
    opcode, payload, buf = _client_recv(sock, buf)
    hello = json.loads(payload)
    check("hello op10 with heartbeat_interval",
          opcode == OP_TEXT and hello.get("op") == 10
          and hello["d"]["heartbeat_interval"] == 2000)
    _client_send_text(sock, json.dumps({"op": 2, "d": {
        "token": "fake-self-test-token", "intents": 0,
        "properties": {"$os": "Linux"}}}))
    opcode, payload, buf = _client_recv(sock, buf)
    ready = json.loads(payload)
    check("READY dispatch with session_id + resume_gateway_url",
          ready.get("t") == "READY"
          and bool(ready["d"].get("session_id"))
          and bool(ready["d"].get("resume_gateway_url")))
    _client_send_text(sock, json.dumps({"op": 1, "d": ready.get("s")}))
    opcode, payload, buf = _client_recv(sock, buf)
    check("heartbeat ACK op11", json.loads(payload).get("op") == 11)
    sock.close()
    thread.join(timeout=5)

    # Close-code flow: server closes 4004 after READY.
    port, thread = _run_server_once("close", close_code=4004)
    sock, buf = _client_connect(port)
    opcode, payload, buf = _client_recv(sock, buf)  # Hello
    _client_send_text(sock, json.dumps({"op": 2, "d": {
        "token": "fake-self-test-token", "intents": 0}}))
    opcode, payload, buf = _client_recv(sock, buf)  # READY
    check("close scenario READY first",
          json.loads(payload).get("t") == "READY")
    opcode, payload, buf = _client_recv(sock, buf)  # close frame
    code = struct.unpack(">H", payload[:2])[0] if len(payload) >= 2 else None
    check("close frame code 4004", opcode == OP_CLOSE and code == 4004)
    sock.close()
    thread.join(timeout=5)

    # Zombie flow: heartbeat gets no ACK (recv must time out).
    port, thread = _run_server_once("zombie")
    sock, buf = _client_connect(port)
    opcode, payload, buf = _client_recv(sock, buf)  # Hello
    _client_send_text(sock, json.dumps({"op": 2, "d": {
        "token": "fake-self-test-token", "intents": 0}}))
    opcode, payload, buf = _client_recv(sock, buf)  # READY
    _client_send_text(sock, json.dumps({"op": 1, "d": 1}))
    sock.settimeout(1.0)
    try:
        _client_recv(sock, buf)
        acked = True
    except (socket.timeout, TimeoutError):
        acked = False
    check("zombie withholds heartbeat ACK", not acked)
    sock.close()
    thread.join(timeout=5)

    if failures:
        print("[self-test] %d failure(s): %s" % (len(failures), failures))
        return 1
    print("[self-test] all mock gateway checks passed")
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Mock Discord gateway (stdlib RFC 6455). "
                    "See docs/TESTING.md for scenarios and limitations.")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--scenario", choices=SCENARIOS, default="normal")
    parser.add_argument("--heartbeat-interval-ms", type=int, default=5000,
                        help="Hello heartbeat_interval (plugin clamps "
                             "to 1000..120000; default 5000 for tests, "
                             "Discord sends ~41250)")
    parser.add_argument("--action-delay", type=float, default=2.0,
                        help="seconds after READY before the scenario "
                             "action (hello-delay: before Hello)")
    parser.add_argument("--auth-timeout", type=float, default=30.0,
                        help="seconds to wait for Identify/Resume")
    parser.add_argument("--close-code", type=int, default=4000,
                        help="close code for --scenario close "
                             "(e.g. 4000/4004/4007/4009/4014)")
    parser.add_argument("--resume-url", default="wss://127.0.0.1:8765",
                        help="resume_gateway_url sent in READY")
    parser.add_argument("--tls-cert", default=None,
                        help="PEM certificate; enables wss://")
    parser.add_argument("--tls-key", default=None, help="PEM private key")
    parser.add_argument("--once", action="store_true",
                        help="exit after the first connection")
    parser.add_argument("--self-test", action="store_true",
                        help="run the raw-socket self-test and exit")
    args = parser.parse_args(argv)

    if args.self_test:
        return self_test()
    if bool(args.tls_cert) != bool(args.tls_key):
        parser.error("--tls-cert and --tls-key must be given together")
    MockGateway(args).serve_forever()
    return 0


if __name__ == "__main__":
    sys.exit(main())
