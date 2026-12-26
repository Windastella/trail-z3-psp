#!/bin/sh
# TRAIL one-click asset extraction for Linux and macOS.
#
# Put your supported US ROM in the roms folder beside EBOOT.PBP, or drag your
# ROM file onto this script, then run:
#
#   chmod +x extract_assets.sh
#   ./extract_assets.sh
#
set -e

DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

if command -v python3 >/dev/null 2>&1; then
  PYTHON=python3
elif command -v python >/dev/null 2>&1; then
  PYTHON=python
else
  echo "Python 3 is required. Install it and try again." >&2
  echo "On Ubuntu/Debian: sudo apt install python3 python3-pil python3-yaml" >&2
  exit 1
fi

exec "$PYTHON" "$DIR/extract_assets.py" "$@"
