#!/bin/bash
# cleanup.sh - remove build output.
#
#   ./cleanup.sh          PyInstaller (build/, dist/) and native builds (out*/)
#   ./cleanup.sh --all    also the vendored native dependencies (vendor/macos,
#                         vendor/windows-x64 and their build caches); the next
#                         ./build.sh rebuilds them (a few minutes each)

set -euo pipefail
cd "$(dirname "$0")"

echo "Cleaning up PyInstaller files..."
rm -rf build/ dist/ __pycache__/

echo "Cleaning up native builds..."
rm -rf out/ out-rel/ out-win/

if [ "${1:-}" = "--all" ]; then
    echo "Cleaning up vendored dependencies..."
    rm -rf vendor/macos vendor/windows-x64 vendor/.build
fi
echo "Done."
