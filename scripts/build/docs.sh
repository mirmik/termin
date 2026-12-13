#!/bin/bash
# Linux bootstrap for the repository's pinned documentation tools.
set -euo pipefail
script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python="${PYTHON_BOOTSTRAP:-$(command -v python3 || command -v python || true)}"
if [[ -z "$python" ]]; then
    echo "ERROR: bootstrap Python was not found." >&2
    exit 1
fi
exec "$python" -I -u "$script_dir/docs.py" "$@"
