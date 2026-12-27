#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
make -j4 zelda3
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cc -I. $(sdl2-config --cflags) tests/coop.c src/*.o snes/*.o third_party/gl_core/*.o third_party/opus-1.3.1-stripped/*.o \
  -Wl,--wrap=Launcher_Run,--wrap=Coop_Start,--wrap=Coop_Frame,--wrap=Coop_EndPlayers,--wrap=CoopRender_ApplyPos,--wrap=AncillaAdd_Arrow,--wrap=sendto \
  $(sdl2-config --libs) -lm -o "$dir/game"

export SDL_AUDIODRIVER=dummy SDL_RENDER_DRIVER=software SDL_VIDEODRIVER=dummy
export ZELDA3_COOP_PORT=$((20000 + $$ % 30000))

run_pair() {
  local scenario="$1" run="$dir/$1" peer host_pid status=0
  for peer in host guest; do
    mkdir -p "$run/$peer/saves"
    ln -s "$PWD/saves/ref" "$run/$peer/saves/ref"
    ln -s "$PWD/zelda3_assets.dat" "$run/$peer/"
    printf '[General]\nExtendedAspectRatio = 16:9\n[Graphics]\nOutputMethod = SDL-Software\n[Sound]\nEnableAudio = 0\n' >"$run/$peer/zelda3.ini"
  done
  printf '*' >"$run/host/saves/sram.dat"
  truncate -s 8192 "$run/host/saves/sram.dat"
  printf untouched >"$run/guest/saves/sram.dat"

  export ZELDA3_COOP_SYNC="$run/sync"
  export ZELDA3_COOP_HOST_READY="$run/host_ready"
  export ZELDA3_COOP_DONE_HOST="$run/host_done"
  export ZELDA3_COOP_DONE_GUEST="$run/guest_done"
  (cd "$run/host"; ZELDA3_COOP_BGDIGEST="$run/host_bg" timeout -k 5 30 "$dir/game") &
  host_pid=$!
  (cd "$run/guest"; GUEST=1 ZELDA3_COOP_BGDIGEST="$run/guest_bg" timeout -k 5 30 "$dir/game") || status=$?
  wait "$host_pid" || status=$?
  ZELDA3_COOP_PORT=$((ZELDA3_COOP_PORT + 2))
  if ((status != 0)); then
    printf '%s failed\n' "$scenario" >&2
    return "$status"
  fi
  test "$(cat "$run/guest/saves/sram.dat")" = untouched || return 1

  if [[ "$scenario" == main ]]; then
    test -s "$run/host_bg"
    test -s "$run/guest_bg"
    diff -u "$run/host_bg" "$run/guest_bg"
  fi
}

if [[ ${1-} == --save-quit ]]; then
  ZELDA3_COOP_SAVE_QUIT=1 run_pair save-quit
elif [[ ${1-} == --carry ]]; then
  ZELDA3_COOP_CARRY=terrain run_pair carry-terrain
  ZELDA3_COOP_CARRY=bomb run_pair carry-bomb
  ZELDA3_COOP_CARRY=contested-bomb run_pair carry-contested-bomb
elif [[ ${1-} == --projectiles ]]; then
  shift
  if [[ $# == 0 ]]; then
    set -- boomerang fire-rod ice-rod hookshot bomb sword-beam
  fi
  failures=0
  for projectile in "$@"; do
    case "$projectile" in
      boomerang|fire-rod|ice-rod|hookshot|bomb|sword-beam) ;;
      *) printf 'Unknown projectile: %s\n' "$projectile" >&2; exit 2 ;;
    esac
    if ! ZELDA3_COOP_PROJECTILE="$projectile" run_pair "$projectile"; then
      failures=$((failures + 1))
    fi
  done
  if ((failures)); then
    printf '%d projectile scenario(s) failed\n' "$failures" >&2
    exit 1
  fi
else
  run_pair main
fi
echo "Co-op checks passed"
