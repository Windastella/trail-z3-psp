#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cc -O2 -Wall -Wextra -I. tests/viewport.c -o "$dir/viewport_test"
"$dir/viewport_test"
echo "Viewport checks passed"
