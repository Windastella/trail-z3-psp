#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cc -O2 -Wall -Wextra -I. tests/coop_state.c src/coop_state.c -o "$dir/coop_state_test"
"$dir/coop_state_test"
echo "Co-op state checks passed"
