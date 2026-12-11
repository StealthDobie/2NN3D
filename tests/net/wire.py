"""Independent localhost peer for the native WebSocket carrier and an IPv6 capability probe."""

import base64
import hashlib
from contextlib import ExitStack, contextmanager
import os
import socket
import struct
import subprocess
import sys

ORIGIN = "http://localhost"


def handshake(key=None, origin=ORIGIN):
    key = key or base64.b64encode(os.urandom(16)).decode("ascii")
    return (f"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: Upgrade\r\n"
            f"Upgrade: websocket\r\nOrigin: {origin}\r\nSec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n").encode()


def frame(opcode, payload):
    mask = os.urandom(4)
    return bytes([0x80 | opcode, 0x80 | len(payload)]) + mask + bytes(
        value ^ mask[i % 4] for i, value in enumerate(payload))


def connect(port):
    sock = socket.create_connection(("127.0.0.1", port), timeout=3)
    sock.settimeout(3)
    return sock


def upgrade(sock):
    sock.sendall(handshake())
    header = b""
    while b"\r\n\r\n" not in header and len(header) < 4096:
        data = sock.recv(256)
        assert data, "peer closed before upgrade"
        header += data
    assert header.startswith(b"HTTP/1.1 101 ")


def exact(sock, size):
    result = b""
    while len(result) < size:
        chunk = sock.recv(size - len(result))
        assert chunk, "peer closed during frame"
        result += chunk
    return result


def exchange(sock, opcode, response, payload):
    sock.sendall(frame(opcode, payload))
    assert exact(sock, 2 + len(payload)) == bytes([0x80 | response, len(payload)]) + payload


def refused(port, request):
    with connect(port) as sock:
        try:
            sock.sendall(request)
            assert sock.recv(1) == b"", "refused connection returned data"
        except ConnectionResetError:
            pass  # A listener can close a full slot before reading the HTTP bytes.


def native_client(executable):
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(3)
        proc = subprocess.Popen([executable, "--join", str(listener.getsockname()[1])])
        try:
            sock, _ = listener.accept()
            with sock:
                sock.settimeout(3)
                with sock.makefile("rb") as stream:
                    assert stream.readline().startswith(b"GET / ")
                    headers = {}
                    for line in stream:
                        if line == b"\r\n":
                            break
                        key, value = line.split(b":", 1)
                        headers[key.lower()] = value.strip()
                    nonce = headers[b"sec-websocket-key"]
                    digest = hashlib.sha1(nonce + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest()
                    sock.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                                 b"Connection: Upgrade\r\nSec-WebSocket-Accept: " +
                                 base64.b64encode(digest) + b"\r\n\r\n")
                    # Interleave a ping between two data fragments on the same connection.
                    sock.sendall(b"\x02\x02ga\x89\x04ping\x80\x02me")
                    for op, data in [(10, b"ping"), (2, b"game"), (8, b"")]:
                        if op == 8:
                            sock.sendall(b"\x88\x00")
                        assert stream.read(2) == bytes([0x80 | op, 0x80 | len(data)])
                        mask = stream.read(4)
                        encoded = stream.read(len(data))
                        assert bytes(v ^ mask[i % 4] for i, v in enumerate(encoded)) == data
            assert proc.wait(timeout=3) == 0
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=3)


@contextmanager
def echo_server(executable, *args):
    proc = subprocess.Popen([executable, "--serve", ORIGIN, *args], stdout=subprocess.PIPE,
                            text=True)
    try:
        yield proc, int(proc.stdout.readline())
    finally:
        proc.terminate()
        proc.wait(timeout=3)


def websocket(executable):
    with echo_server(executable) as (proc, port):
        for _ in range(6):
            refused(port, handshake(origin="http://elsewhere"))
        refused(port, b"G" * 4096)
        refused(port, handshake().replace(b"Host:", b"X: a\r\n" * 33 + b"Host:"))
        with ExitStack() as stack:
            # Occupy every per-address slot with an unfinished upgrade and check timeout release.
            partial = [stack.enter_context(connect(port)) for _ in range(4)]
            for sock in partial:
                sock.sendall(b"GET / HTTP/1.1\r\n")
            refused(port, handshake())
            for sock in partial:
                sock.settimeout(7)
                assert sock.recv(1) == b""
        with connect(port) as slow, connect(port) as player:
            upgrade(slow)
            upgrade(player)
            slow.sendall(frame(2, b"\xfe"))
            # The fixture fills the slow peer until its send call reports NET_DROPPED.
            assert proc.stdout.readline().strip() == "backpressure observed"
            exchange(player, 9, 10, b"ping")
            exchange(player, 2, 2, b"game\x00state")
            exchange(player, 8, 8, struct.pack("!H", 1000))
            assert player.recv(1) == b""
        print("Rejected upgrades release slots. A second player echoed, ponged and closed "
              "while the first stopped reading.")

    with echo_server(executable, "5") as (_, port), ExitStack() as stack:
        players = [stack.enter_context(connect(port)) for _ in range(5)]
        for player in players:
            upgrade(player)
        refused(port, handshake())
        exchange(players[-1], 2, 2, b"fifth player")
        print("Five players shared one address with the configured limit.")


if __name__ == "__main__":
    if sys.argv[1] == "ipv6":
        try:
            with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as probe:
                probe.bind(("::1", 0))
        except OSError as err:
            print(f"IPv6 localhost unavailable: {err}")
            sys.exit(77)
        sys.exit(subprocess.call([sys.argv[2], "--ipv6"]))
    websocket(sys.argv[2])
    native_client(sys.argv[2])
