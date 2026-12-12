"""Exercise both localhost carriers in one POSIX host and check its final counters."""
import signal
import socket
import subprocess
import sys
import time

from wire import connect, exchange, upgrade


def check(sig):
    with subprocess.Popen([sys.argv[1]], stdout=subprocess.PIPE, text=True) as host:
        try:
            udp, ws = map(int, host.stdout.readline().split())
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client, connect(ws) as ws_peer:
                client.settimeout(3)
                client.connect(("127.0.0.1", udp))
                upgrade(ws_peer)
                for _ in range(100):
                    client.send(b"\x01")
                exchange(ws_peer, 2, 2, b"\x01")
                assert client.recv(32) == b"\x01"
                time.sleep(2 if sig == signal.SIGTERM else 0.1)
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as extra:
                    extra.settimeout(2)
                    extra.connect(("127.0.0.1", udp))
                    extra.send(b"\x01")
                    assert extra.recv(32) == b"\x02", "missing full reason"
                exchange(ws_peer, 2, 2, b"\x03")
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
