#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
# Keep instrumented objects and saves separate from normal builds.
cp -r src snes third_party "$dir/"
ln -s "$PWD"/{Makefile,version.mk,package.json,zelda3_assets.dat} "$dir/"
cp tests/single_player.c "$dir/"
cd "$dir"
printf '[General]\nDisableFrameDelay = 1\n[Graphics]\nOutputMethod = SDL-Software\n[Sound]\nEnableAudio = 1\n' >zelda3.ini
flags="-O1 -g -I. $(sdl2-config --cflags) -fsanitize=alignment -fno-sanitize-recover=alignment"
gcc $flags -c single_player.c
CFLAGS="$flags" make -B -j8 zelda3 \
  LDFLAGS="-fsanitize=alignment single_player.o -Wl,--wrap=Launcher_Run,--wrap=ZeldaRunFrame"
export SDL_AUDIODRIVER=dummy SDL_RENDER_DRIVER=software SDL_VIDEODRIVER=dummy
timeout 30 ./zelda3 >result
grep 'Created save in slot one' result
test "$(stat -c %s saves/sram.dat)" = 8192
RELOAD_SAVE=1 timeout 30 ./zelda3 >result
grep 'Loaded saved game' result
