#!/bin/bash
# Package a canonical Linux archive or publish a separate Linux-only release.
# Only publish-sdk-ci.yml may replace the paired sdk-latest-ci release.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

SDK_PREFIX="${SDK_PREFIX:-$SCRIPT_DIR/sdk}"
RELEASE_TAG="${RELEASE_TAG:-sdk-linux-local}"
REPO="${REPO:-mirmik/termin}"
BUILD_WHEELS=0
PACKAGE_ONLY=0
PUBLISH_DIR=""
TRIGGER_DIFFUSION_EDITOR=0
DIFFUSION_EDITOR_REPO="${DIFFUSION_EDITOR_REPO:-mirmik/diffusion-editor}"

usage() {
    cat <<EOF
Usage: task package:sdk -- [OPTIONS]       (local archive and checksum)
       task ci:publish-sdk -- [OPTIONS]    (also force-push tag and update release)

Options:
  --sdk DIR           SDK directory to package (default: ./sdk)
  --repo OWNER/REPO   GitHub repository (default: mirmik/termin)
  --tag TAG           Linux-only release tag (default: sdk-linux-local, sdk-latest-ci reserved)
  --build-wheels      Rebuild wheels in the selected SDK before packaging
  --publish-dir DIR   Archive output directory outside the SDK (default: mktemp)
  --package-only      Stop before changing any tags or GitHub releases
  --trigger-diffusion-editor
                      Trigger diffusion-editor CI after publishing
  --help, -h          Show this help

Environment:
  SDK_PREFIX          SDK directory alternative to --sdk
  REPO                GitHub repository alternative to --repo
  RELEASE_TAG         Release tag alternative to --tag
  DIFFUSION_EDITOR_REPO
                      Downstream repository to trigger
  GH_TOKEN            Optional token for gh; otherwise gh's login is used
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --sdk)
            SDK_PREFIX="$2"
            shift 2
            ;;
        --sdk=*)
            SDK_PREFIX="${1#--sdk=}"
            shift
            ;;
        --repo)
            REPO="$2"
            shift 2
            ;;
        --repo=*)
            REPO="${1#--repo=}"
            shift
            ;;
        --tag)
            RELEASE_TAG="$2"
            shift 2
            ;;
        --tag=*)
            RELEASE_TAG="${1#--tag=}"
            shift
            ;;
        --build-wheels)
            BUILD_WHEELS=1
            shift
            ;;
        --package-only)
            PACKAGE_ONLY=1
            shift
            ;;
        --publish-dir)
            PUBLISH_DIR="$2"
            shift 2
            ;;
        --publish-dir=*)
            PUBLISH_DIR="${1#--publish-dir=}"
            shift
            ;;
        --trigger-diffusion-editor)
            TRIGGER_DIFFUSION_EDITOR=1
            shift
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

if [[ $PACKAGE_ONLY -eq 1 && $TRIGGER_DIFFUSION_EDITOR -eq 1 ]]; then
    echo "ERROR: --trigger-diffusion-editor requires publishing." >&2
    exit 1
fi
if [[ $PACKAGE_ONLY -eq 0 ]] && ! command -v gh >/dev/null 2>&1; then
    echo "ERROR: gh CLI is required. Install it and run 'gh auth login' first." >&2
    exit 1
fi
if ! command -v git >/dev/null 2>&1; then
    echo "ERROR: git is required." >&2
    exit 1
fi
channel=latest-ci
if [[ $PACKAGE_ONLY -eq 0 ]]; then
    channel=local
    if [[ "${RELEASE_TAG,,}" == sdk-latest-ci || -z "$RELEASE_TAG" || "$RELEASE_TAG" == -* ]]; then
        echo "ERROR: sdk-latest-ci is reserved for the paired Linux and Windows workflow. Choose a Linux-only tag." >&2
        exit 1
    fi
    if [[ ! "$REPO" =~ ^[[:alnum:]_.-]+/[[:alnum:]_.-]+$ ]]; then
        echo "ERROR: --repo must be a GitHub OWNER/REPO." >&2
        exit 1
    fi
    push_url="$(git -C "$SCRIPT_DIR" remote get-url --push --all origin)"
    push_url="${push_url%.git}"
    case "${push_url,,}" in
        "git@github.com:${REPO,,}"|"ssh://git@github.com/${REPO,,}"|"https://github.com/${REPO,,}") ;;
        *)
            echo "ERROR: origin must have exactly one push URL matching github.com/$REPO." >&2
            exit 1
            ;;
    esac
fi
SDK_PREFIX="$(cd "$SDK_PREFIX" 2>/dev/null && pwd -P || true)"
if [[ -z "$SDK_PREFIX" || ! -d "$SDK_PREFIX" ]]; then
    echo "ERROR: SDK directory not found. Build Termin SDK first or pass --sdk DIR." >&2
    exit 1
fi

if [[ -z "$PUBLISH_DIR" ]]; then
    PUBLISH_DIR="$(mktemp -d)"
fi
PUBLISH_DIR="$(realpath -m -- "$PUBLISH_DIR")"
if [[ "$PUBLISH_DIR" == "$SDK_PREFIX" || "$PUBLISH_DIR" == "$SDK_PREFIX/"* ]]; then
    echo "ERROR: --publish-dir must be outside the SDK being packaged." >&2
    exit 1
fi
mkdir -p "$PUBLISH_DIR"

sha="$(git -C "$SCRIPT_DIR" rev-parse HEAD)"
branch="$(git -C "$SCRIPT_DIR" rev-parse --abbrev-ref HEAD)"

if [[ $BUILD_WHEELS -eq 1 ]]; then
    echo "Building SDK wheelhouse from local SDK..."
    SDK_PREFIX="$SDK_PREFIX" "$SCRIPT_DIR/scripts/build/wheels.sh" --wheel-dir "$SDK_PREFIX/wheels"
fi

sdk_asset="termin-sdk-linux-x86_64-py314t-$channel.tar.zst"
checksum_asset="termin-sdk-linux-x86_64-py314t-$channel.sha256"

echo "Validating, packing and re-verifying SDK: $SDK_PREFIX"
PYTHONPATH="$SCRIPT_DIR/core/termin-build-tools${PYTHONPATH:+:$PYTHONPATH}" \
    "$SDK_PREFIX/bin/termin_python" -m termin_build.sdk_release package \
    --sdk-prefix "$SDK_PREFIX" \
    --platform linux-x86_64 \
    --channel "$channel" \
    --output-dir "$PUBLISH_DIR" \
    --repository "$REPO" \
    --source-sha "$sha" \
    --source-ref "$branch"

if [[ $PACKAGE_ONLY -eq 1 ]]; then
    echo "Local SDK archive and checksum: $PUBLISH_DIR"
    exit 0
fi

"$SDK_PREFIX/bin/termin_python" "$SCRIPT_DIR/scripts/ci/verify-sdk-release.py" \
    "$PUBLISH_DIR" --channel local --repository "$REPO" --sha "$sha"

echo "Publishing Linux release $RELEASE_TAG in $REPO"
git -C "$SCRIPT_DIR" tag -f "$RELEASE_TAG" "$sha"
git -C "$SCRIPT_DIR" push origin "refs/tags/$RELEASE_TAG" --force

if gh release view "$RELEASE_TAG" --repo "$REPO" >/dev/null 2>&1; then
    gh release edit "$RELEASE_TAG" \
        --repo "$REPO" \
        --title "Termin SDK Linux" \
        --notes "Local Linux Full SDK packaged at $sha." \
        --prerelease
else
    gh release create "$RELEASE_TAG" \
        --repo "$REPO" \
        --title "Termin SDK Linux" \
        --notes "Local Linux Full SDK packaged at $sha." \
        --prerelease
fi

gh release upload "$RELEASE_TAG" \
    "$PUBLISH_DIR/$sdk_asset" \
    "$PUBLISH_DIR/$checksum_asset" \
    --repo "$REPO" \
    --clobber

if [[ $TRIGGER_DIFFUSION_EDITOR -eq 1 ]]; then
    echo "Triggering diffusion-editor CI in $DIFFUSION_EDITOR_REPO"
    gh api "repos/${DIFFUSION_EDITOR_REPO}/dispatches" \
        --method POST \
        --field event_type=termin-sdk-published \
        --field "client_payload[termin_sha]=$sha" \
        --field "client_payload[release_tag]=$RELEASE_TAG" \
        --field "client_payload[asset]=$sdk_asset"
fi

cat <<EOF
Published:
  release: https://github.com/$REPO/releases/tag/$RELEASE_TAG
  asset:   $sdk_asset
  sha256:  $checksum_asset
EOF
