#!/usr/bin/env bash
set -euo pipefail

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root="$repo/build/psp/coop-test"
stage="$repo/build/psp/TRAIL"
app=org.ppsspp.PPSSPP

if [[ ! -s "$stage/zelda3_assets.dat" ]]; then
  echo "Missing $stage/zelda3_assets.dat" >&2
  exit 1
fi

for role in host guest; do
  if [[ -f "$root/$role/pid" ]] && kill -0 "$(cat "$root/$role/pid")" 2>/dev/null; then
    echo "The $role test instance is already running." >&2
    exit 1
  fi
done

for role in host guest; do
  profile="$root/$role"
  game="$profile/memstick/PSP/GAME/TRAIL"
  mkdir -p "$game/saves"
  if [[ ! -f "$profile/ppsspp.ini" ]]; then
    server=False
    nickname="TRAIL Guest"
    mac=02:00:00:00:00:32
    if [[ "$role" == host ]]; then
      server=True
      nickname="TRAIL Host"
      mac=02:00:00:00:00:31
    fi
    cat >"$profile/ppsspp.ini" <<EOF
[General]
AutoRun = True
PauseOnLostFocus = False
WindowWidth = 640
WindowHeight = 363

[SystemParam]
NickName = $nickname
MacAddress = $mac

[Network]
EnableWlan = True
EnableAdhocServer = $server
proAdhocServer = localhost
AdhocServerRelayMode = 0
AdhocUseUdp = False
PortOffset = 10000
EnableUPnP = False
EOF
  fi
  install -m 644 "$stage/EBOOT.PBP" "$game/EBOOT.PBP"
  install -m 644 "$stage/zelda3_assets.dat" "$game/zelda3_assets.dat"
  if [[ ! -f "$game/zelda3.ini" ]]; then
    cp "$stage/zelda3.ini" "$game/zelda3.ini"
  fi
done

host_save="$root/host/memstick/PSP/GAME/TRAIL/saves/sram.dat"
if [[ ! -f "$host_save" && -f "$stage/saves/sram.dat" ]]; then
  cp "$stage/saves/sram.dat" "$host_save"
fi

launch() {
  local profile="$root/$1"
  # PPSSPP uses shared memory to assign distinct loopback addresses.
  flatpak run --device=shm --filesystem="$profile:rw" "$app" \
    --memstick="$profile/memstick" \
    --config="$profile/ppsspp.ini" \
    --controlconfig="$profile/controls.ini" \
    "$profile/memstick/PSP/GAME/TRAIL/EBOOT.PBP" \
    >"$profile/ppsspp.log" 2>&1 </dev/null &
  instance_pid=$!
  printf '%s\n' "$instance_pid" >"$profile/pid"
}

launch host
host_pid=$instance_pid
launch guest
guest_pid=$instance_pid
status=0
wait "$host_pid" || status=$?
wait "$guest_pid" || status=$?
exit "$status"
