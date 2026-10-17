#!/bin/sh
# Runs Octopussy (upstream/octopussy, branch ps5-port) on this Mac as the backend for the PS5
# bond-server proxy. State lives in runtime/, never in the source tree.
#
#   scripts/backend.sh build      go build -> runtime/octopussy; rebuild runtime/data from the 1.3.0 content
#   scripts/backend.sh start      start on 0.0.0.0:$OCTOPUSSY_PORT (default 8417)
#   scripts/backend.sh stop|status|logs [n]
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/upstream/octopussy"
RUN="${OCTOPUSSY_RUNTIME:-$ROOT/runtime}"
PORT="${OCTOPUSSY_PORT:-8417}"
BIN="$RUN/octopussy"
PIDFILE="$RUN/octopussy.pid"
LOG="$RUN/octopussy.log"

running() { [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE")" 2>/dev/null; }

case "${1:-}" in
  build)
    mkdir -p "$RUN"
    ( cd "$SRC" && go build -o "$BIN" . )
    python3 -I "$ROOT/tools/build_data.py" "$ROOT/upstream/pc-server/data-1.3.0" "$RUN/data"
    echo "built $BIN ($(git -C "$SRC" rev-parse --short HEAD))"
    ;;
  start)
    if running; then echo "already running (pid $(cat "$PIDFILE"))"; exit 0; fi
    [ -x "$BIN" ] || { echo "no build: run $0 build first"; exit 1; }
    cd "$RUN"
    # A fixed signing key, so a backend restart does not invalidate the game's current token.
    [ -f "$RUN/jwt.pem" ] || openssl genrsa -out "$RUN/jwt.pem" 2048 2>/dev/null
    # OCTOPUSSY_DEV keeps the detailed request/response log (logs/debug-*.log) for the bring-up.
    OCTOPUSSY_ADDR="0.0.0.0:$PORT" OCTOPUSSY_DATA="$RUN/data" OCTOPUSSY_DB="$RUN/octopussy.db" \
      OCTOPUSSY_JWT_KEY_FILE="$RUN/jwt.pem" OCTOPUSSY_DEV="${OCTOPUSSY_DEV:-true}" \
      nohup "$BIN" >> "$LOG" 2>&1 &
    echo $! > "$PIDFILE"
    for _ in $(seq 1 50); do
      if curl -fsS -o /dev/null "http://127.0.0.1:$PORT/health" 2>/dev/null; then
        echo "Octopussy $(git -C "$SRC" rev-parse --short HEAD) on 0.0.0.0:$PORT (pid $(cat "$PIDFILE")), data in $RUN"
        exit 0
      fi
      running || { echo "exited during startup, see $LOG"; tail -20 "$LOG"; exit 1; }
      sleep 0.2
    done
    echo "not answering after 10 s, see $LOG"; exit 1
    ;;
  stop)
    if running; then kill "$(cat "$PIDFILE")"; rm -f "$PIDFILE"; echo stopped; else echo "not running"; fi
    ;;
  status)
    if running; then echo "running (pid $(cat "$PIDFILE")) on :$PORT"; else echo "not running"; exit 1; fi
    ;;
  logs)
    tail -n "${2:-100}" "$LOG"
    ;;
  *)
    echo "usage: $0 build|start|stop|status|logs [n]"; exit 2
    ;;
esac
