"""Exercise the published handbook in an offline Chromium tab."""

from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys
import time
from zipfile import BadZipFile


ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / path) for path in ("scripts/test", "scripts/build", "platform/termin-web-core/tests")]

from handbook.browser import offline_reader
from handbook.catalogues import catalogues
from handbook.edition import edition, fresh_archive
from handbook.figures import figures
from handbook.inspectors import inspectors
from handbook.layout import layout
from handbook.links import links
from handbook.navigation import navigation
from handbook.search import search


BROWSER_SUITES = {
    "search": search,
    "navigation": navigation,
    "catalogues": catalogues,
    "figures": figures,
    "inspectors": inspectors,
    "layout": layout,
}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, prog="task test:docs --", allow_abbrev=False)
    parser.add_argument("path", type=Path, nargs="?",
                        help="existing Termin.zip or site directory (default: build a fresh portable book)")
    suites = ["links", *BROWSER_SUITES]
    parser.add_argument("--only", action="append", choices=suites, help="run only this group (repeatable)")
    args = parser.parse_args()
    path = args.path or fresh_archive()
    print(f"Testing {path}", flush=True)
    with edition(path) as root:
        for name in dict.fromkeys(args.only or suites):
            print(f"[{name}]", flush=True)
            start = time.monotonic()
            if name == "links":
                links(root)
            else:
                with offline_reader(root) as reader:
                    reader.size(1340)
                    BROWSER_SUITES[name](reader)
            print(f"  passed in {time.monotonic() - start:.1f}s", flush=True)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, BadZipFile, RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit(f"ERROR: {error}")
