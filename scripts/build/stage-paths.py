"""Print the two relative product paths consumed by direct native stage scripts."""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "core" / "termin-build-tools"))

from termin_build.sdk_profiles import load_sdk_profiles  # noqa: E402


if __name__ == "__main__":
    profile_name, configuration = sys.argv[1:]
    profile = load_sdk_profiles(ROOT).profile(profile_name)
    print(profile.sdk_prefix)
    print(profile.build_directory_name(configuration))
