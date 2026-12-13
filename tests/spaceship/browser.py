"""Exercise the public Spaceship demo in a fresh, signed-out Chromium session."""
import argparse
from urllib.parse import parse_qs, urlsplit

from playwright.sync_api import sync_playwright

SITE = "https://nn3d-spaceship-test.splitdawig.chatgpt.site/"
TIMEOUT_MS = 20_000
FLIGHT_ASSETS = ("flight.js", "flight.wasm", "flight.data")
THRUST_DELTA = 8


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def check_thrust(page):
    canvas = page.locator("#canvas")
    canvas.focus()
    require(canvas.evaluate("canvas => canvas === document.activeElement"),
            "Canvas is not focused")
    before = page.evaluate("window.flight.state.speed")
    page.keyboard.down("w")
    try:
        after = page.wait_for_function(
            "target => window.flight.state.speed > target && window.flight.state.speed",
            arg=before + THRUST_DELTA,
        ).json_value()
    finally:
        page.keyboard.up("w")
    return before, after


def check_fleet(page):
    require(page.evaluate("window.flight.state.fleet") == 0, "Expected an empty starting fleet")
    page.get_by_role("button", name="Add 1,000 ships", exact=True).click()
    page.wait_for_function("window.flight.state.fleet === 1000")
    require(page.locator("#ship-count").inner_text().strip() == "1,000 ships",
            "The displayed fleet count did not change")
    page.locator('[data-key="clear"]').click()
    page.wait_for_function("window.flight.state.fleet === 0")


def run(page):
    assets = {}
    errors = []

    def record_asset(response):
        name = urlsplit(response.url).path.rsplit("/", 1)[-1]
        if name in FLIGHT_ASSETS:
            assets[name] = response

    page.on("response", record_asset)
    page.on("pageerror", lambda error: errors.append(str(error)))
    response = page.goto(SITE, wait_until="domcontentloaded")
    require(response is not None and response.ok, f"Public demo did not load: {response}")
    page.wait_for_function("Number.isFinite(window.flight?.state?.speed)")
    for name in FLIGHT_ASSETS:
        require(name in assets and assets[name].ok, f"Missing or failed flight asset: {name}")
    before, after = check_thrust(page)
    check_fleet(page)
    require(not errors, f"Uncaught browser errors: {errors}")
    version = parse_qs(urlsplit(assets["flight.js"].url).query).get("v", ["unknown"])[0]
    print(f"Spaceship v{version} passed with speed {before:.1f} to {after:.1f} "
          "and fleet 0 to 1,000 to 0")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--chromium", help="Use a specific Chromium executable")
    args = parser.parse_args()
    with sync_playwright() as playwright:
        with playwright.chromium.launch(
            executable_path=args.chromium,
            timeout=TIMEOUT_MS,
            args=["--use-angle=swiftshader", "--enable-unsafe-swiftshader"],
        ) as app:
            page = app.new_page(locale="en-US")
            page.set_default_timeout(TIMEOUT_MS)
            run(page)
