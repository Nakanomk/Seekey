#!/usr/bin/env bash
# User-only local build and activation. No service or package-manager commands.
set -euo pipefail
exec python3 -I -S "$(dirname -- "${BASH_SOURCE[0]}")/installer.py" "$@"
