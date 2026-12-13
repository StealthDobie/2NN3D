"""Measure Rover's fixed LOD camera route on desktop or Chromium."""

import argparse
from functools import partial
import hashlib
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import platform
import re
from statistics import median
import subprocess
import sys
from threading import Thread
from urllib.parse import unquote, urlsplit

SAMPLES = 120
NANOSECONDS_PER_SECOND = 1_000_000_000
BUDGETS = (120, 60)
SUMMARY = re.compile(
    r"LOD (full|lean) cap=(\d+) size=(\d+)x(\d+) frames=(\d+) triangles=(\d+) "
    r"median_ns=([\d.]+) p95_ns=(\d+) fine=(\d+) trim=(\d+) box=(\d+)"
)
ENVIRONMENT = re.compile(r"LOD environment (\S+) (\d+) (.+)")


def report(lines, preset):
    summary = [m for line in lines if (m := SUMMARY.fullmatch(line))]
    environment = [m for line in lines if (m := ENVIRONMENT.fullmatch(line))]
    interval_lines = [line for line in lines if line.startswith("LOD intervals_ns ")]
    if len(summary) != 1 or len(environment) != 1 or len(interval_lines) != 1:
        raise ValueError("expected exactly one completed LOD route")
    actual, cap, width, height, frames, triangles, midpoint, p95, *levels = summary[0].groups()
    durations = sorted(map(int, interval_lines[0].split()[2:]))
    if actual != preset or int(frames) != SAMPLES or len(durations) != SAMPLES:
        raise ValueError("unexpected LOD preset or incomplete timing sample")
    if min(durations) <= 0 or sum(map(int, levels)) != SAMPLES:
        raise ValueError("invalid timings or missing detail levels")
    pace, draws, renderer = environment[0].groups()
    if int(draws) < SAMPLES or int(triangles) < SAMPLES:
        raise ValueError("the route did not render scene geometry")
    if min(int(width), int(height)) <= 0 or (preset == "full") != (int(cap) == 0):
        raise ValueError("unexpected drawable size or detail cap")

    def percentile(rank):
        return durations[(rank * SAMPLES + 99) // 100 - 1]

    if median(durations) != float(midpoint) or percentile(95) != int(p95):
        raise ValueError("sample durations disagree with Rover's timing summary")
    return {
        "schema_version": 1,
        "route": "rover-lod-tour",
        "interval": "callback_start_to_callback_start",
        "platform": platform.platform(),
        "device": renderer,
        "pacing": pace,
        "preset": preset,
        "drawable_px": [int(width), int(height)],
        "frames": SAMPLES,
        "draw_calls": int(draws),
        "triangles": int(triangles),
        "detail_frames": dict(zip(("fine", "trim", "box"), map(int, levels))),
        "frame_ns": {"median": median(durations), "p95": percentile(95),
                     "p99": percentile(99), "worst": durations[-1]},
        "budget": {str(fps): {"budget_ns": NANOSECONDS_PER_SECOND / fps,
                              "strictly_over": sum(ns * fps > NANOSECONDS_PER_SECOND
                                                   for ns in durations)}
                   for fps in BUDGETS},
    }


def desktop(executable, preset):
    command = [str(executable), "--lod-run", f"--lod={preset}"]
    result = subprocess.run(command, text=True, capture_output=True, timeout=120)
    if result.returncode:
        raise ValueError(f"Rover exited with {result.returncode}: {result.stderr.strip()}")
    return result.stdout.splitlines()


class GameFiles(SimpleHTTPRequestHandler):
    def log_message(self, *_):
        pass


def fetched_asset(response, origin, paths):
    url = urlsplit(response.url)
    path = unquote(url.path.lstrip("/"))
    if (url.scheme, url.netloc) == origin and path.startswith("assets/") and response.ok:
        paths.add(path)


def browser(html, preset):
    from playwright.sync_api import sync_playwright

    handler = partial(GameFiles, directory=html.parent)
    with ThreadingHTTPServer(("127.0.0.1", 0), handler) as server, sync_playwright() as playwright:
        worker = Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            chromium = playwright.chromium.launch(channel="chrome", headless=False)
            try:
                page = chromium.new_page(no_viewport=True)
                page.bring_to_front()
                lines = []
                failures = []
                page.on("pageerror", lambda problem: failures.append(str(problem)))
                page.on("console", lambda message: lines.extend(message.text.splitlines()))
                page.add_init_script("""
                    window.routeWasHidden = document.hidden;
                    document.addEventListener('visibilitychange', () => {
                        window.routeWasHidden ||= document.hidden;
                    });
                """)
                authority = f"127.0.0.1:{server.server_port}"
                origin = ("http", authority)
                external_assets = set()
                page.on("response", lambda response: fetched_asset(response, origin, external_assets))
                address = f"http://{authority}/{html.name}"
                page.goto(f"{address}?lod={preset}&lod-run=1")
                for _ in range(240):
                    if failures or any(line.startswith("LOD intervals_ns ") for line in lines):
                        break
                    page.wait_for_timeout(250)
                if failures or page.evaluate("window.routeWasHidden"):
                    raise ValueError(f"hidden tab or JavaScript error: {failures}")
                session = chromium.new_browser_cdp_session()
                try:
                    gpu = session.send("SystemInfo.getInfo")["gpu"]
                    renderer = gpu.get("auxAttributes", {}).get("glRenderer")
                finally:
                    session.detach()
                return lines, {
                    "target": "webgl2",
                    "chrome": chromium.version,
                    "chrome_renderer": renderer,
                    "device_pixel_ratio": page.evaluate("window.devicePixelRatio"),
                    "external_assets": sorted(external_assets),
                }
            finally:
                chromium.close()
        finally:
            server.shutdown()
            worker.join()


def artifact_paths(entry, web):
    assets = entry.parent / "assets"
    if not web and not assets.is_dir():
        raise ValueError("Rover assets are missing beside the native executable")
    generated = [entry.with_suffix(ext) for ext in (".html", ".js", ".wasm", ".data")]
    inputs = generated if web else [entry]
    return inputs + sorted(path for path in assets.rglob("*") if path.is_file())


def describe_files(entry, web):
    files = artifact_paths(entry, web)
    return {path.relative_to(entry.parent).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in files}


def effective_files(entry, web, before, after, external_assets):
    if web:
        package = {entry.with_suffix(ext).name for ext in (".html", ".js", ".wasm", ".data")}
        keys = package | set(external_assets)
    else:
        keys = before.keys() | after.keys()
    if any(name not in before or before[name] != after.get(name) for name in keys):
        raise ValueError("build or assets changed during the benchmark")
    return {name: before[name] for name in sorted(keys)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--native", type=Path, metavar="ROVER")
    target.add_argument("--browser", type=Path, metavar="ROVER.HTML")
    parser.add_argument("--preset", choices=("full", "lean"), default="full")
    args = parser.parse_args()
    web = args.browser is not None
    entry = (args.native or args.browser).resolve(strict=True)
    before = describe_files(entry, web)
    if web:
        lines, environment = browser(entry, args.preset)
    else:
        lines = desktop(entry, args.preset)
        environment = {"target": "native"}
    after = describe_files(entry, web)
    identities = effective_files(entry, web, before, after, environment.get("external_assets", ()))
    result = report(lines, args.preset)
    result.update(environment, artifact_sha256=identities)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    try:
        main()
    except (ImportError, OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f"benchmark rejected: {error}")
