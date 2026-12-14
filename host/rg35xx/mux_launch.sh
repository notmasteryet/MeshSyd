#!/bin/sh
# HELP: MeshSyd: MeshCore over USB
# ICON: meshsyd
# GRID: MeshSyd

# muOS starts apps with the working directory at /: enter the app's folder ourselves.
APP_DIR="$(cd "$(dirname "$0")" && pwd)"

# muOS environment: SDL video driver, controller mapping, CPU governor, HOME
[ -f /opt/muos/script/var/func.sh ] && . /opt/muos/script/var/func.sh
command -v SETUP_APP >/dev/null 2>&1 && SETUP_APP "meshsyd" ""

cd "$APP_DIR" || exit 1
# saved state (history, settings, node snapshots) next to the app
export MESHSYD_HOME="$APP_DIR/data"
mkdir -p "$MESHSYD_HOME"
# keep the last 3 sessions' logs: run.log (newest), run.1.log, run.2.log
[ -f run.1.log ] && mv -f run.1.log run.2.log
[ -f run.log ] && mv -f run.log run.1.log
./meshsyd >run.log 2>&1
sync
