"""Exercise routed admission, gameplay and shutdown over both localhost carriers."""
import signal
import socket
import struct
import subprocess
import sys
import time

from wire import connect, exact, frame, upgrade

CONTROL = struct.Struct("<BIQBBHIQQ")
DATA = struct.Struct("<BIHIHBHIH")
PROTOCOL = 72
VERSION = 1
TAG = 0xC1
REQUEST, CHALLENGE, RESPONSE, CONNECTED, KEEPALIVE = range(1, 6)


class Client:
    def __init__(self, sock, websocket=False):
        self.sock = sock
        self.websocket = websocket
        self.salt = 0

    def send(self, packet):
        self.sock.sendall(frame(2, packet) if self.websocket else packet)

    def receive(self):
        if not self.websocket:
            return self.sock.recv(1200)
        opcode, size = exact(self.sock, 2)
        assert opcode == 0x82 and size < 126
        return exact(self.sock, size)

    def join(self, nonce, full=False):
        self.send(CONTROL.pack(0, PROTOCOL, nonce, TAG, REQUEST, VERSION, 0, 0, 0))
        challenge = CONTROL.unpack(self.receive())
        assert challenge[:7] == (0, PROTOCOL, nonce, TAG, CHALLENGE, VERSION, 0)
        issued, cookie = challenge[-2:]
        assert cookie
        self.send(CONTROL.pack(0, PROTOCOL, nonce, TAG, RESPONSE, VERSION, 0, issued, cookie))
        reply = self.receive()
        if full:
            assert reply == b"\x02", "missing full reason"
            return
        self.salt = ((cookie ^ (cookie >> 32)) & 0xffffffff) or 1
        assert CONTROL.unpack(reply) == (0, PROTOCOL, nonce, TAG, CONNECTED, VERSION,
                                         self.salt, issued, cookie)

    def command(self, sequence, value):
        self.send(DATA.pack(1, PROTOCOL, VERSION, self.salt, sequence, 0, 0, 0, 1) + bytes([value]))

    def expect(self, value):
        packet = self.receive()
        while packet[0] == 0:
            assert CONTROL.unpack(packet)[4] == KEEPALIVE
            packet = self.receive()
        fields = DATA.unpack_from(packet)
        assert fields[:4] == (1, PROTOCOL, VERSION, self.salt)
        assert fields[-1] == 1 and packet[DATA.size:] == bytes([value])


def check(sig):
    with subprocess.Popen([sys.argv[1]], stdout=subprocess.PIPE, text=True) as host:
        try:
            udp, ws = map(int, host.stdout.readline().split())
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock, connect(ws) as ws_peer:
                sock.settimeout(3)
                sock.connect(("127.0.0.1", udp))
                upgrade(ws_peer)
                first = Client(sock)
                second = Client(ws_peer, websocket=True)
                first.join(1)
                second.join(2)
                for sequence in range(100):
                    first.command(sequence, 1)
                second.command(0, 1)
                first.expect(1)
                second.expect(1)
                time.sleep(2 if sig == signal.SIGTERM else 0.1)
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as extra:
                    extra.settimeout(2)
                    extra.connect(("127.0.0.1", udp))
                    Client(extra).join(3, full=True)
                second.command(1, 3)
                second.expect(3)
                host.send_signal(sig)
                output, _ = host.communicate(timeout=3)
                assert host.returncode == 0, host.returncode
                joins, leaves, moved, ticks, limited, polls = map(int, output.split())
                print(sig.name, output.strip())
                assert (joins, leaves, moved) == (2, 2, 3)
                assert ticks > 0 and limited > 0 and polls <= ticks * 128
        finally:
            if host.poll() is None:
                host.kill()


for shutdown in (signal.SIGTERM, signal.SIGINT):
    check(shutdown)
