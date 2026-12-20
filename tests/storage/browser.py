"""Check the served Rover build in an isolated Chromium profile."""

import os
import re
import sys

from playwright.sync_api import expect, sync_playwright


def press(page, key):
    page.locator("#canvas").focus()
    page.keyboard.press(key, delay=160)


def view(page, camera, storage, key=None):
    if key:
        press(page, key)
    title = re.compile(rf"\b{camera}\b.*settings {storage}$")
    expect(page).to_have_title(title, timeout=15000)


def check(browser, url):
    context = browser.new_context()
    page = context.new_page()
    page.goto(url)
    view(page, "chase", "session-only")
    view(page, "free", "persistent", "c")
    page.reload()
    view(page, "free", "persistent")
    page.close()

    page = context.new_page()
    page.goto(url)
    view(page, "free", "persistent")
    key, saved = page.evaluate(
        "Object.entries(localStorage).find(([, value]) => value.includes('camera=free'))"
    )
    print("Camera restored after reload and on a new page")

    # A quota error and a silently ignored write both leave the old mode on disk.
    for failure in ["throw new DOMException('full', 'QuotaExceededError')", "return"]:
        page.evaluate("() => { Storage.prototype.setItem = () => {" + failure + "} }")
        view(page, "chase", "session-only", "r")
        assert page.evaluate("key => localStorage.getItem(key)", key) == saved
        page.reload()
        view(page, "free", "persistent")
    view(page, "chase", "persistent", "r")
    page.reload()
    view(page, "chase", "persistent")
    page.evaluate("""() => {
        const original = Storage.prototype.setItem;
        Storage.prototype.setItem = function(...args) {
            original.apply(this, args);
            Storage.prototype.getItem = () => { throw new DOMException('denied', 'SecurityError') };
        };
    }""")
    view(page, "free", "session-only", "c")
    print("Failed writes and readback reported, saved camera preserved on write failure")

    for text in [
        "version=1\ncamera=bad\n",
        "version=1\ncamera=free\nbind.camera=WW\n",
        "version=1\ncamera=free\nbind.camera=W\n",
        "version=1\ncamera=free\nbind.camera=G\n",
        "version=1\ncamera=free\nbind.camera=R\n",
        "version=2\ncamera=free\n",
        "é" * 3000,
    ]:
        page.evaluate("([key, text]) => localStorage.setItem(key, text)", [key, text])
        page.reload()
        view(page, "chase", "session-only")
        view(page, "free", "session-only", "c")
        assert page.evaluate("key => localStorage.getItem(key)", key) == text
    print("Malformed, newer and oversized preferences preserved")

    page.add_init_script("""
        Object.defineProperty(window, 'localStorage', {
            get() { throw new DOMException('denied', 'SecurityError') }
        })
    """)
    page.reload()
    view(page, "chase", "session-only")
    view(page, "free", "session-only", "c")
    page.reload()
    view(page, "chase", "session-only")
    print("Camera remains usable when storage is denied")
    context.close()


def rebind_camera(page, key):
    for action in ["Tab", "ArrowDown", "Enter", key, "Tab"]:
        press(page, action)


def wait_for_frames(page):
    page.evaluate('''() => new Promise(resolve => {
        let count = 0;
        function frame() {
            if (++count === 5) resolve();
            else requestAnimationFrame(frame);
        }
        requestAnimationFrame(frame);
    })''')


def check_bindings(browser, url):
    context = browser.new_context()
    page = context.new_page()
    page.goto(url)
    view(page, "chase", "session-only")
    rebind_camera(page, "f")
    view(page, "chase", "persistent")
    key, saved = page.evaluate(
        "Object.entries(localStorage).find(([, value]) => value.includes('bind.camera=F'))"
    )
    assert "bind.reset=R\n" in saved

    # A harmless restore leaves the camera mode, the stored value and the old key alone.
    page.reload()
    view(page, "chase", "persistent")
    press(page, "c")
    wait_for_frames(page)
    view(page, "chase", "persistent")
    assert page.evaluate("key => localStorage.getItem(key)", key) == saved
    view(page, "free", "persistent", "f")
    page.close()

    page = context.new_page()
    page.goto(url)
    view(page, "free", "persistent")
    view(page, "chase", "persistent", "r")
    rebind_camera(page, "r")
    view(page, "chase", "persistent")
    saved = page.evaluate("key => localStorage.getItem(key)", key)
    assert "bind.camera=R\n" in saved and "bind.reset=F\n" in saved

    page.reload()
    wait_for_frames(page)
    view(page, "chase", "persistent")
    assert page.evaluate("key => localStorage.getItem(key)", key) == saved
    view(page, "free", "persistent", "r")
    view(page, "chase", "persistent", "f")
    assert page.evaluate("key => localStorage.getItem(key)", key) == saved
    print("Keyboard remaps and conflict swaps restored without firing a bound action")

    page.evaluate("() => { Storage.prototype.setItem = () => {} }")
    rebind_camera(page, "q")
    view(page, "chase", "session-only")
    view(page, "free", "session-only", "q")
    assert page.evaluate("key => localStorage.getItem(key)", key) == saved
    page.reload()
    view(page, "chase", "persistent")
    view(page, "free", "persistent", "r")
    print("Failed remap saves keep the current session usable and preserve the saved pair")

    # Preferences written before remaps were added still restore with the default keys.
    page.evaluate("key => localStorage.setItem(key, 'version=1\\ncamera=free\\n')", key)
    page.reload()
    view(page, "free", "persistent")
    view(page, "chase", "persistent", "r")
    view(page, "free", "persistent", "c")
    print("Older camera-only settings still use the default bindings")
    context.close()


def check_external_changes(browser, url):
    context = browser.new_context()
    page = context.new_page()
    page.goto(url)
    view(page, "chase", "session-only")
    view(page, "free", "persistent", "c")
    key, saved = page.evaluate(
        "Object.entries(localStorage).find(([, value]) => value.includes('camera=free'))"
    )

    writer = context.new_page()
    writer.goto(url)
    for text in ["version=2\ncamera=chase\n", "version=1\ncamera=bad\n",
                 "version=1\ncamera=chase\nbind.camera=W\n"]:
        writer.evaluate("([key, text]) => localStorage.setItem(key, text)", [key, text])
        page.bring_to_front()
        view(page, "chase", "session-only", "r")
        assert writer.evaluate("key => localStorage.getItem(key)", key) == text
        writer.evaluate("([key, saved]) => localStorage.setItem(key, saved)", [key, saved])
        page.reload()
        view(page, "free", "persistent")
    print("Malformed, newer and conflicting settings from another tab survived later saves")
    context.close()


if __name__ == "__main__":
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(
            executable_path=os.getenv("CHROMIUM"), args=["--enable-unsafe-swiftshader"]
        )
        try:
            check(browser, sys.argv[1])
            check_bindings(browser, sys.argv[1])
            check_external_changes(browser, sys.argv[1])
        finally:
            browser.close()
