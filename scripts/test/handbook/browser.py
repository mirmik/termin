"""Small offline reader driven by the same DevTools client as Termin Web."""

from __future__ import annotations

from contextlib import contextmanager
import json
from pathlib import Path
import time
from urllib.parse import unquote, urlsplit

from browser_smoke import chromium_page, evaluate


PROBES = Path(__file__).parent / "probes"
FRAMES = "new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(() => resolve(true))))"


def check(ok, message: str) -> None:
    if not ok:
        raise RuntimeError(message)


def browser_errors(events: list[dict], root: str) -> list[str]:
    errors = []
    for event in events:
        method, data = event["method"], event["params"]
        if method == "Network.requestWillBeSent":
            url = data["request"]["url"]
            if not url.startswith((root, "data:", "blob:")):
                errors.append(f"request outside the book: {url}")
        elif method == "Network.loadingFailed":
            errors.append(f"{data['type']}: {data['errorText']}")
        elif method == "Runtime.exceptionThrown":
            details = data["exceptionDetails"]
            errors.append(details.get("exception", {}).get("description", details["text"]))
        elif method == "Log.entryAdded" and data["entry"]["level"] == "error":
            errors.append(data["entry"]["text"])
        elif method == "Runtime.consoleAPICalled" and data["type"] in {"error", "assert"}:
            errors.append("console: " + " ".join(str(a.get("value", a.get("description"))) for a in data["args"]))
    return errors


class Reader:
    def __init__(self, browser, root: Path):
        self.browser = browser
        self.call = browser.call
        self.root = root
        self.base = root.as_uri() + "/"
        self.portable = (root / "sources/index.html").is_file()
        self.page = "about:blank"
        self.width = 0

    def js(self, expression: str):
        return evaluate(self.browser, expression)

    def probe(self, name: str, **params):
        """Run a local test script in the page, without adding anything to the book."""
        code = (PROBES / f"{name}.js").read_text(encoding="utf-8")
        helpers = (PROBES / "helpers.js").read_text(encoding="utf-8")
        return self.js(f"(async (params) => {{\n{helpers}\n{code}\n}})({json.dumps(params)})\n"
                       f"//# sourceURL=handbook-{name}.js")

    def verify(self) -> None:
        errors = browser_errors(self.browser.events, self.base)
        self.browser.events.clear()
        if errors:
            raise RuntimeError(" | ".join(errors[:4]))

    def wait(self, test: str, timeout: float = 6) -> None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.js(test):
                return
            self.verify()
            time.sleep(.025)
        actual = self.js("[location.href,document.readyState,document.querySelector('#reader output')?.textContent]")
        raise RuntimeError(f"Timed out waiting for {test}, found {actual}")

    def size(self, width: int, *, dark: bool = False) -> None:
        self.width = width
        self.call("Emulation.setDeviceMetricsOverride", {
            "width": width, "height": 900, "deviceScaleFactor": 1, "mobile": width <= 500,
        })
        self.call("Emulation.setEmulatedMedia", {
            "features": [{"name": "prefers-color-scheme", "value": "dark" if dark else "light"}],
        })

    def arrived(self, url: str) -> None:
        self.page = unquote(url.removeprefix(self.base))
        self.wait(f"location.href === {json.dumps(url)} && document.readyState === 'complete'")
        self.js(FRAMES)
        self.verify()

    def open(self, path: str) -> None:
        self.verify()
        url = self.base + path
        self.page = path
        reply = self.call("Page.navigate", {"url": url})
        if "errorText" in reply:
            raise RuntimeError(f"Failed to open {path}: {reply['errorText']}")
        self.arrived(url)

    def click(self, selector: str) -> None:
        # A link can cover several lines. Its bounding-box centre may belong to another link.
        x, y = self.probe("point", selector=selector)
        for event in ("mousePressed", "mouseReleased"):
            self.call("Input.dispatchMouseEvent", {
                "type": event, "x": x, "y": y, "button": "left", "clickCount": 1,
                "buttons": int(event == "mousePressed"),
            })

    def target(self, selector: str) -> str:
        url = self.js(f"document.querySelector({json.dumps(selector)})?.href")
        check(url and url.startswith(self.base), f"Expected a local link at {selector}, got {url}")
        return url

    def follow(self, selector: str, path: str = "") -> str:
        url = self.target(selector)
        actual = unquote(urlsplit(url.removeprefix(self.base)).path)
        check(not path or actual == path, f"Expected {path}, got {actual}")
        self.click(selector)
        self.arrived(url)
        return actual

    def key(self, name: str) -> None:
        vk = {"Enter": 13, "Escape": 27, "ArrowDown": 40, "ArrowUp": 38, "/": 191}[name]
        for kind in ("rawKeyDown", "keyUp"):
            self.call("Input.dispatchKeyEvent", {
                "type": kind, "key": name, "code": "Slash" if name == "/" else name,
                "windowsVirtualKeyCode": vk, "nativeVirtualKeyCode": vk,
            })

    def upload(self, selector: str, file: Path, index: int = 0) -> None:
        document = self.call("DOM.getDocument")["root"]["nodeId"]
        inputs = self.call("DOM.querySelectorAll", {"nodeId": document, "selector": selector})["nodeIds"]
        self.call("DOM.setFileInputFiles", {"nodeId": inputs[index], "files": [str(file)]})


@contextmanager
def offline_reader(root: Path):
    with chromium_page(
        "--headless=new", "--disable-gpu", "--disable-component-update", "--no-default-browser-check",
        "--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE localhost, EXCLUDE 127.0.0.1",
    ) as browser:
        browser.socket.settimeout(45)
        browser.call("Network.enable")
        browser.call("Network.setCacheDisabled", {"cacheDisabled": True})
        browser.call("Network.emulateNetworkConditions", {
            "offline": True, "latency": 0, "downloadThroughput": 0, "uploadThroughput": 0,
        })
        browser.events.clear()
        reader = Reader(browser, root)
        try:
            yield reader
            reader.verify()
        except Exception as error:
            # Keep long, URL-escaped extraction paths out of failures about a book-local link.
            reason = str(error).replace(reader.base, "")
            raise RuntimeError(f"{reader.page} at {reader.width}px: {reason}") from error
