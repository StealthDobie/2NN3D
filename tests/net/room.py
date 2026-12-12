"""Run the same room client over native UDP and Chromium WebSocket on localhost."""
import argparse
import math
import os
import select
import subprocess
from contextlib import contextmanager
from pathlib import Path

from playwright.sync_api import sync_playwright

TIMEOUT = 8
ORIGIN = "http://localhost/"  # Allowed by nn3d_server_reference.


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


@contextmanager
def process(binary, argument):
    with subprocess.Popen([binary, argument], stdout=subprocess.PIPE, text=True) as child:
        try:
            yield child
        finally:
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    child.kill()


def startup(child):
    ready, _, _ = select.select([child.stdout], [], [], TIMEOUT)
    require(ready, f"Startup timeout for {child.args}")
    # Both binaries flush exactly one line before waiting for the other participant.
    line = os.read(child.stdout.fileno(), 128)
    require(line.endswith(b"\n"), f"Incomplete startup from {child.args} {line!r}")
    return line.decode("ascii").strip()


def browser_client(page, web, port):
    # Supply only the local build artifacts. Chromium opens both WebSockets itself.
    page.context.grant_permissions(["local-network-access"], origin=ORIGIN)
    script = (web / "nn3d_room_client.js").read_bytes()
    wasm = (web / "nn3d_room_client.wasm").read_bytes()
    page.route(ORIGIN + "nn3d_room_client.js", lambda route:
               route.fulfill(content_type="text/javascript", body=script))
    page.route(ORIGIN + "nn3d_room_client.wasm", lambda route:
               route.fulfill(content_type="application/wasm", body=wasm))
    html = """<script>
        var lines = [];
        var Module = {
            arguments: [location.search.slice(1)],
            print: line => lines.push(line),
            printErr: line => lines.push("ERROR " + line),
            onAbort: reason => lines.push("ERROR " + reason)
        };
    </script><script src="nn3d_room_client.js"></script>"""
    page.route(ORIGIN + "?" + port, lambda route:
               route.fulfill(content_type="text/html", body=html))
    page.on("pageerror", lambda error: print("Chromium", error))
    page.on("console", lambda msg: print("Chromium", msg.text) if msg.type == "error" else None)
    page.goto(ORIGIN + "?" + port)
    page.wait_for_function("lines.some(line => line === 'PASS' || line.startsWith('ERROR'))")
    output = page.evaluate("lines")
    require(output[-1] == "PASS", f"Browser client failed {output}")
    return output


def verify(udp, ws):
    print("UDP", udp)
    print("WebSocket", ws)
    require(len(udp) == len(ws) == 3 and udp[-1] == ws[-1] == "PASS", "Incomplete client run")
    last_tick = 0
    for step in range(2):
        native, browser = udp[step].split(), ws[step].split()
        require(native[:2] == ["STATE", str(2 * step + 1)], "Wrong native acknowledgement")
        require(browser[:2] == ["STATE", "1"], "Wrong browser acknowledgement")
        require(native[2:] == browser[2:], "Clients received different authoritative states")
        tick, slot0, gen0, owner0, z0, slot1, gen1, owner1, z1 = native[2:]
        require(int(tick) > last_tick, "Authoritative tick did not advance")
        last_tick = int(tick)
        nodes = (slot0, gen0, slot1, gen1)
        require(slot0 != slot1 and int(gen0) and int(gen1), "Expected two distinct nodes")
        require(owner0 != owner1 and int(owner0) and int(owner1), "Expected two owners")
        if step == 0:
            initial_nodes, first, second = nodes, owner0, owner1
        else:
            require(nodes == initial_nodes, "Node identities changed during rejoin")
            require(owner0 == first and owner1 != second, "Wrong ownership after rejoin")
        distance = (1 if step == 0 else 3) / 60**2
        require(math.isclose(float(z0), -distance, abs_tol=1e-7), "Unexpected forward position")
        require(math.isclose(float(z1), distance, abs_tol=1e-7), "Unexpected reverse position")


def run(page, native, web):
    with process(native / "nn3d_server_reference", "--room") as server:
        udp, ws = startup(server).split()
        with process(native / "nn3d_room_client", udp) as client:
            require(startup(client) == "READY", "Native client did not join first")
            browser = browser_client(page, web, ws)
            output, _ = client.communicate(timeout=TIMEOUT)
            require(client.returncode == 0, f"Native client exited with {client.returncode}")
            verify(output.splitlines(), browser)
        server.terminate()
        stats, _ = server.communicate(timeout=2)
        require(server.returncode == 0, f"Server exited with {server.returncode}")
        joins, leaves, _, ticks, limited, _ = map(int, stats.split())
        require(joins == 3 and leaves >= 1 and ticks > 0 and limited == 0,
                f"Unexpected server counters {stats}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native_build", type=Path)
    parser.add_argument("web_build", type=Path)
    parser.add_argument("--chromium", help="Use a specific Chromium executable")
    args = parser.parse_args()
    with sync_playwright() as playwright:
        with playwright.chromium.launch(executable_path=args.chromium,
                                        timeout=TIMEOUT * 1000) as app:
            tab = app.new_page()
            tab.set_default_timeout(TIMEOUT * 1000)
            run(tab, args.native_build / "tests/net", args.web_build / "tests/net")
    print("Room interoperability passed")
