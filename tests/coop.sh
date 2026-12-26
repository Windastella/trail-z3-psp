#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
make -j4 zelda3
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cc -I. $(sdl2-config --cflags) tests/coop.c src/*.o snes/*.o third_party/gl_core/*.o third_party/opus-1.3.1-stripped/*.o \
  -Wl,--wrap=Launcher_Run,--wrap=Coop_Start,--wrap=Coop_Frame,--wrap=sendto $(sdl2-config --libs) -lm -o "$dir/game"
for peer in host guest; do
  mkdir -p "$dir/$peer/saves"
  ln -s "$PWD/saves/ref" "$dir/$peer/saves/ref"
  ln -s "$PWD/zelda3_assets.dat" "$dir/$peer/"
  printf '[General]\nDisableFrameDelay = 1\n[Graphics]\nOutputMethod = SDL-Software\n[Sound]\nEnableAudio = 0\n' >"$dir/$peer/zelda3.ini"
done
printf '*' >"$dir/host/saves/sram.dat"
truncate -s 8192 "$dir/host/saves/sram.dat"
printf untouched >"$dir/guest/saves/sram.dat"
export SDL_AUDIODRIVER=dummy SDL_RENDER_DRIVER=software SDL_VIDEODRIVER=dummy
export ZELDA3_COOP_PORT=$((20000 + $$ % 30000))
export ZELDA3_COOP_SYNC="$dir/sync"
export ZELDA3_COOP_HOST_READY="$dir/host_ready"
(cd "$dir/host"; timeout 20 ../game) &
pid=$!
(cd "$dir/guest"; GUEST=1 timeout 20 ../game)
wait "$pid"
test "$(cat "$dir/guest/saves/sram.dat")" = untouched
echo "Co-op checks passed"
