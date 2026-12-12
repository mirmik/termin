"""List embedded assets of an offline Termin HTML file without running it."""
import argparse
import base64
import gzip
from html.parser import HTMLParser
from pathlib import Path


class Contents(HTMLParser):
    def __init__(self) -> None:
        super().__init__()
        self.assets: dict[str, str] = {}
        self.current: str | None = None

    def handle_starttag(self, tag, attrs):
        if tag != "script":
            return
        self.current = dict(attrs).get("data-termin-asset")
        if self.current is not None:
            if self.current in self.assets:
                raise ValueError(f"duplicate asset: {self.current}")
            self.assets[self.current] = ""

    def handle_data(self, data):
        if self.current is not None:
            self.assets[self.current] += data

    def handle_endtag(self, tag):
        if tag == "script":
            self.current = None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("html", type=Path)
    parser.add_argument("--scene", type=Path, help="save scene.trpkg to a new file")
    args = parser.parse_args()
    page = Contents()
    data = args.html.read_bytes()
    page.feed(data.decode("utf-8"))
    page.close()
    if not page.assets:
        parser.error("no embedded assets")
    if args.scene and "scene.trpkg" not in page.assets:
        parser.error("no scene.trpkg in this page")
    print(f"{'bytes':>10} {'gzip':>10} {'base64':>10}  asset")
    inline = 0
    scene = None
    for name, encoded in page.assets.items():
        packed = base64.b64decode(encoded, validate=True)
        raw = gzip.decompress(packed)
        print(f"{len(raw):10} {len(packed):10} {len(encoded):10}  {name}")
        inline += len(encoded)
        if name == "scene.trpkg":
            scene = raw
    print(f"HTML: {len(data)} bytes = {inline} base64 + {len(data) - inline} other bytes")
    if args.scene:
        with args.scene.open("xb") as file:
            file.write(scene)


if __name__ == "__main__":
    main()
