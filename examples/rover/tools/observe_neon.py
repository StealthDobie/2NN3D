"""Measure foreground Chrome animation callback cadence during Neon driving."""

import argparse
from functools import partial
import hashlib
from http.server import ThreadingHTTPServer
import json
from math import ceil
from pathlib import Path
import re
from statistics import median
from threading import Thread
from time import monotonic
from urllib.parse import quote

from benchmark_lod import GameFiles, describe_files, effective_files, fetched_asset

WARMUP = 30
TIMEOUT_MS = 30_000
NEON_ASSET = "assets/neon/road.pack"
QUALITY_EVENT = re.compile(r"adaptive quality|quality target|frame budget|target.*(?:fps|hz|120|60)", re.I)
RENDER_READY = """
    (() => {
        const prototype = WebGL2RenderingContext.prototype;
        const draw = prototype.drawElements;
        prototype.drawElements = function (...args) {
            const result = draw.apply(this, args);
            window.neonDrew = true;
            prototype.drawElements = draw;
            return result;
        };
    })();
"""
COLLECT = """
    ({warmup, samples}) => {
        window.callbackTimes = [];
        window.callbackCaptureHidden = document.hidden;
        function visibilityChanged() {
            window.callbackCaptureHidden ||= document.hidden;
        }
        document.addEventListener('visibilitychange', visibilityChanged);
        function frame(timestamp) {
            if (warmup > 0) {
                warmup--;
            } else {
                window.callbackTimes.push(timestamp);
            }
            if (window.callbackTimes.length <= samples) {
                requestAnimationFrame(frame);
            } else {
                document.removeEventListener('visibilitychange', visibilityChanged);
            }
        }
        requestAnimationFrame(frame);
    }
"""


def cadence(page, samples, warmup):
    page.evaluate(COLLECT, {"samples": samples, "warmup": warmup})
    page.wait_for_function("window.callbackTimes.length > " + str(samples))
    stamps, hidden = page.evaluate("[window.callbackTimes, window.callbackCaptureHidden]")
    if hidden:
        raise ValueError("a measured tab was hidden")
    intervals = sorted(end - start for start, end in zip(stamps, stamps[1:]))
    if intervals[0] <= 0:
        raise ValueError("callback timestamps did not increase")
    return {
        "intervals": len(intervals),
        "p50_ms": median(intervals),
        "p95_ms": intervals[ceil(0.95 * samples) - 1],
        "p99_ms": intervals[ceil(0.99 * samples) - 1],
        "worst_ms": intervals[-1],
    }


def observe(context, url, origin, mode, samples):
    page = context.new_page()
    page.set_default_timeout(TIMEOUT_MS)
    try:
        page.bring_to_front()
        if mode == "idle":
            page.goto("about:blank")
            return cadence(page, samples, WARMUP)

        external_assets = set()
        failed_assets = []
        errors = []
        events = []
        started = monotonic()

        def console(message):
            for line in message.text.splitlines():
                if QUALITY_EVENT.search(line):
                    events.append({"elapsed_ms": round((monotonic() - started) * 1000),
                                   "text": line})

        def response_received(response):
            fetched_asset(response, origin, external_assets)
            if response.status >= 400 and response.url.startswith(url.rsplit("/", 1)[0] + "/assets/"):
                failed_assets.append(f"{response.status} {response.url}")

        page.on("console", console)
        page.on("response", response_received)
        page.on("requestfailed", lambda request: errors.append(f"request failed: {request.url}"))
        page.on("pageerror", lambda problem: errors.append(str(problem)))
        page.add_init_script(RENDER_READY)
        page.goto(f"{url}?neon=1&quality={mode}")
        page.wait_for_function("window.neonDrew === true")
        if NEON_ASSET not in external_assets:
            raise ValueError("the Neon road pack was not fetched")
        canvas = page.locator("#canvas")
        canvas.evaluate("(canvas) => { canvas.tabIndex = 0; canvas.focus(); }")
        page.keyboard.press("KeyR", delay=100)
        page.keyboard.down("KeyW")
        try:
            result = cadence(page, samples, WARMUP)
        finally:
            page.keyboard.up("KeyW")
        page.keyboard.press("KeyR", delay=100)
        if failed_assets or errors:
            raise ValueError(f"{mode}: {failed_assets + errors}")
        return dict(result, drawable=canvas.evaluate("(canvas) => [canvas.width, canvas.height]"),
                    external_assets=sorted(external_assets), console_events=events)
    finally:
        page.close()


def package_hashes(entry):
    hashes = describe_files(entry, True)
    manifest = entry.parent / "web_asset_manifest.js"
    if manifest.is_file():
        hashes[manifest.name] = hashlib.sha256(manifest.read_bytes()).hexdigest()
    return hashes


def browser(entry, headless, samples):
    from playwright.sync_api import sync_playwright

    before = package_hashes(entry)
    handler = partial(GameFiles, directory=entry.parent)
    with ThreadingHTTPServer(("127.0.0.1", 0), handler) as server, sync_playwright() as playwright:
        worker = Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            chrome = playwright.chromium.launch(channel="chrome", headless=headless,
                                                 timeout=TIMEOUT_MS)
            try:
                context = chrome.new_context(viewport={"width": 1280, "height": 720},
                                             device_scale_factor=1)
                cdp = chrome.new_browser_cdp_session()
                try:
                    gpu = cdp.send("SystemInfo.getInfo")["gpu"]
                finally:
                    cdp.detach()
                origin = ("http", f"127.0.0.1:{server.server_port}")
                url = f"{origin[0]}://{origin[1]}/{quote(entry.name)}"
                modes = {mode: observe(context, url, origin, mode, samples)
                         for mode in ("idle", "auto120", "auto60")}
                report = {"chrome": chrome.version, "headless": headless,
                          "chrome_renderer": gpu.get("auxAttributes", {}).get("glRenderer"),
                          "metric": "requestAnimationFrame callback interval",
                          "warmup_callbacks": WARMUP,
                          "modes": modes}
            finally:
                chrome.close()
        finally:
            server.shutdown()
            worker.join()

    assets = {path for mode in ("auto120", "auto60")
              for path in modes[mode]["external_assets"]}
    manifest = "web_asset_manifest.js"
    if manifest in before or (entry.parent / manifest).is_file():
        assets.add(manifest)
    after = package_hashes(entry)
    report["artifacts_sha256"] = effective_files(entry, True, before, after, assets)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="directory containing the built rover.html")
    parser.add_argument("--headless", action="store_true", help="smoke-test without a window")
    parser.add_argument("--samples", type=int, default=120, help="intervals per mode (default: 120)")
    args = parser.parse_args()
    if not 1 <= args.samples <= 1000:
        parser.error("--samples must be between 1 and 1000")
    try:
        print(json.dumps(browser(args.build.resolve() / "rover.html", args.headless, args.samples),
                         indent=2))
    except (ImportError, OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
