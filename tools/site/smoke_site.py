"""Opens the landing page in headless Chrome and fails on an uncaught page error.

It serves site/ on a free local port, loads index.html, scrolls through the page so that every section starts its
scripts and loads its data, and reports any uncaught exception. Run from the repository root:
python3 tools/site/smoke_site.py. The Site workflow runs it with the Chrome that the runner image provides.
"""
from __future__ import annotations

import functools
import http.server
import sys
import threading
from pathlib import Path

from playwright.sync_api import sync_playwright

SITE = Path(__file__).resolve().parents[2] / "site"


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    """Serves site/ without a log line per request."""

    def log_message(self, format: str, *args: object) -> None:
        pass


def main() -> int:
    handler = functools.partial(QuietHandler, directory=str(SITE))
    # Only the local browser needs access. The OS assigns a free port.
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_address[1]}/"
    errors: list[str] = []
    try:
        with sync_playwright() as p:
            # Use the runner's browser. Wait for browser events even on a cold runner.
            browser = p.chromium.launch(channel="chrome", timeout=0)
            page = browser.new_page()
            page.set_default_timeout(0)
            page.on("pageerror", lambda e: errors.append(str(e).splitlines()[0]))
            page.add_init_script("addEventListener('error', () => { window.pageFailed = true })")
            page.goto(url)
            # Cover every viewport, including the final partial one. Let the
            # intersection observers see each scroll before the next paint.
            page.evaluate("""async () => {
                const frame = () => new Promise(requestAnimationFrame);
                const root = document.scrollingElement;
                for (let top = 0; ; top += innerHeight) {
                    scrollTo({top, behavior: 'instant'});
                    await frame();
                    await frame();
                    if (top + innerHeight >= root.scrollHeight || window.pageFailed) break;
                }
            }""")
            # A hidden panel can defer drawing. Its section still reports
            # completion of the data request, even when WebGL is unavailable.
            page.wait_for_function("""() => window.pageFailed || !document.querySelector(
                '[data-unet-data="loading"], [data-notebook-data="loading"], ' +
                '[data-attrib-data="loading"], [data-finetune-data="loading"]'
            )""")
            browser.close()
    finally:
        server.shutdown()
        server.server_close()
    for error in errors:
        print(f"page error: {error}", file=sys.stderr)
    print(f"smoke_site: {len(errors)} page errors")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
