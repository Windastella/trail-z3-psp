#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
make -j4 zelda3
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cc -I. $(sdl2-config --cflags) tests/coop.c src/*.o snes/*.o third_party/gl_core/*.o third_party/opus-1.3.1-stripped/*.o \
  -Wl,--wrap=Launcher_Run,--wrap=Coop_Start,--wrap=Coop_Frame,--wrap=Coop_EndPlayers,--wrap=sendto \
  $(sdl2-config --libs) -lm -o "$dir/game"
for peer in host guest; do
  mkdir -p "$dir/$peer/saves"
  ln -s "$PWD/saves/ref" "$dir/$peer/saves/ref"
  ln -s "$PWD/zelda3_assets.dat" "$dir/$peer/"
  printf '[General]\n[Graphics]\nOutputMethod = SDL-Software\n[Sound]\nEnableAudio = 0\n' >"$dir/$peer/zelda3.ini"
done
printf '*' >"$dir/host/saves/sram.dat"
truncate -s 8192 "$dir/host/saves/sram.dat"
printf untouched >"$dir/guest/saves/sram.dat"
export SDL_AUDIODRIVER=dummy SDL_RENDER_DRIVER=software SDL_VIDEODRIVER=dummy
export ZELDA3_COOP_PORT=$((20000 + $$ % 30000))
export ZELDA3_COOP_SYNC="$dir/sync"
export ZELDA3_COOP_HOST_READY="$dir/host_ready"
export ZELDA3_COOP_DONE_HOST="$dir/host_done"
export ZELDA3_COOP_DONE_GUEST="$dir/guest_done"
(cd "$dir/host"; ZELDA3_COOP_BGDIGEST="$dir/host_bg" timeout -k 5 30 ../game) &
pid=$!
(cd "$dir/guest"; GUEST=1 ZELDA3_COOP_BGDIGEST="$dir/guest_bg" timeout -k 5 30 ../game)
wait "$pid"
test "$(cat "$dir/guest/saves/sram.dat")" = untouched
# The guest rebuilds the room background from its own data: tilemaps, CHR
# (minus the animated tile window) and palette must match the host's.
test -s "$dir/host_bg"
test -s "$dir/guest_bg"
diff -u "$dir/host_bg" "$dir/guest_bg"
echo "Co-op checks passed"
