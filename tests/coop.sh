#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
make -j4 zelda3
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cc -I. $(sdl2-config --cflags) tests/coop.c src/*.o snes/*.o third_party/gl_core/*.o third_party/opus-1.3.1-stripped/*.o \
  -Wl,--wrap=Launcher_Run,--wrap=Coop_Start,--wrap=Coop_Frame,--wrap=sendto,--wrap=ZeldaDrawPpuFrame \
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
export ZELDA3_COOP_ARRIVED="$dir/arrived"
(cd "$dir/host"; ZELDA3_COOP_FRAMES="$dir/host_frames" timeout -k 5 30 ../game) &
pid=$!
(cd "$dir/guest"; GUEST=1 ZELDA3_COOP_FRAMES="$dir/guest_frames" timeout -k 5 30 ../game)
wait "$pid"
test "$(cat "$dir/guest/saves/sram.dat")" = untouched
python3 - "$dir/host_frames" "$dir/guest_frames" "$dir/arrived" <<'EOF'
import sys

def load(path):
    frames = {}
    for line in open(path):
        tick, digest = line.split()
        frames[int(tick)] = digest
    return frames

host = load(sys.argv[1])
guest = load(sys.argv[2])
assert host, "host logged no frames"
assert guest, "guest logged no frames"
common = sorted(set(host) & set(guest))
assert len(common) >= 60, f"only {len(common)} frames compared"
arrival = int(open(sys.argv[3]).read())
assert common[-1] == max(guest), "last guest frame was not compared"
assert common[-1] >= arrival + 30, f"guest stopped at tick {common[-1]}, arrival {arrival}"
# A room transition streams its VRAM over several frames, so the guest's frames
# may lag briefly; once settled the last frames must match pixel for pixel.
settled = 0
for t in reversed(common):
    if host[t] != guest[t]:
        break
    settled += 1
bad = [t for t in common if host[t] != guest[t]]
assert settled >= 20, f"guest did not settle: only {settled} matching trailing frames"
assert len(bad) * 2 < len(common), f"{len(bad)} of {len(common)} frames differ"
print(f"compared {len(common)} frames ({len(bad)} transitional), "
      f"{settled} matching trailing, host reached the overworld at tick {arrival}")
EOF
echo "Co-op checks passed"
