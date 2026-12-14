#!/bin/sh
# MeshSyd's room server (room/, a copy of upstream examples/simple_room_server + a "posts" console command),
# built with MeshCore's own board environments: a generated config = the submodule's platformio.ini + one env
# that extends <board>_room_server with its sources swapped for room/. Usage:
#   tools/build_room.sh [board env] [upload port]     e.g. tools/build_room.sh RAK_4631_room_server /dev/cu.usbmodem14601
set -e
cd "$(dirname "$0")/../meshcore"
BASE=${1:-RAK_4631_room_server}
PIO=${PIO:-$HOME/.platformio/penv/bin/pio}
CONF=platformio.meshsyd_room.ini   # must sit in the project folder; kept out of git by the submodule's info/exclude
EX=$(git rev-parse --git-path info/exclude)
grep -qx "$CONF" "$EX" 2>/dev/null || echo "$CONF" >> "$EX"
cat platformio.ini > "$CONF"
cat >> "$CONF" <<INI

[env:meshsyd_room]
extends = env:$BASE
build_src_filter = \${env:$BASE.build_src_filter}
  -<../examples/simple_room_server>
  +<../../room>
INI
if [ -n "$2" ]; then
  "$PIO" run -c "$CONF" -e meshsyd_room -t upload --upload-port "$2"
else
  "$PIO" run -c "$CONF" -e meshsyd_room
fi
