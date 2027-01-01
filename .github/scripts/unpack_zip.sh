#!/usr/bin/env bash
# Usage: unpack_zip.sh <archive> <folder>. The Windows runners of GitHub have no unzip, but 7-Zip.
set -euo pipefail
if command -v unzip > /dev/null; then
	unzip -q "$1" -d "$2"
else
	7z x -y -bso0 -bsp0 "-o$2" "$1"
fi
