"""Check the exact SDK assets to be uploaded before moving a release tag."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import zipfile


def verify_pair(folder: Path, platform: str, channel: str, repository: str, sha: str) -> set[str]:
    stem = f"termin-sdk-{platform}-py314t-{channel}"
    windows = platform == "windows-x86_64"
    archive = folder / (stem + (".zip" if windows else ".tar.zst"))
    checksum = folder / (stem + ".sha256")
    with archive.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if checksum.read_text(encoding="utf-8").splitlines() != [f"{digest}  {archive.name}"]:
        raise ValueError(f"{checksum.name} must contain exactly the SHA-256 of {archive.name}")
    if windows:
        with zipfile.ZipFile(archive) as sdk:
            manifest = json.loads(sdk.read("manifest.json"))
    else:
        manifest = json.loads(subprocess.check_output(
            ["tar", "--zstd", "-xOf", str(archive), "manifest.json"]
        ))
    expected = {
        "schema": 1,
        "name": "termin-sdk",
        "channel": channel,
        "asset": archive.name,
        "platform": platform,
        "python": "py314t",
        "profile_id": "full",
        "repository": repository,
        "sha": sha,
    }
    if not isinstance(manifest, dict):
        raise ValueError(f"{archive.name} has an invalid manifest")
    for field, value in expected.items():
        if manifest.get(field) != value:
            raise ValueError(f"{archive.name}: expected {field}={value!r}, got {manifest.get(field)!r}")
    return {archive.name, checksum.name}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--channel", choices=("latest-ci", "local"), required=True)
    parser.add_argument("--repository", required=True)
    parser.add_argument("--sha", required=True)
    args = parser.parse_args()
    try:
        assets = verify_pair(args.folder, "linux-x86_64", args.channel, args.repository, args.sha)
        if args.channel == "latest-ci":
            assets |= verify_pair(args.folder, "windows-x86_64", args.channel, args.repository, args.sha)
            if {path.name for path in args.folder.iterdir()} != assets:
                raise ValueError("the shared SDK release must contain only the two verified platform pairs")
    except (OSError, KeyError, ValueError, zipfile.BadZipFile, subprocess.CalledProcessError) as error:
        print(f"SDK release verification failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
