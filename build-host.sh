#!/usr/bin/env bash
# Build & run Aero Camera on the host (x86_64) for testing.
set -euo pipefail

cd "$(dirname "$0")"

echo "=== Building Aero Camera (host, x86_64) ==="
make clean
make "$@"

echo
echo "=== Running ==="
# Themes are referenced by relative path "data/themes/..." so run from project root.
./aero-camera
