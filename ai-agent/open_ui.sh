#!/usr/bin/env bash
# Start the AI WebUI if needed, then open it in the default browser.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
HOST="${SCRCPY_AI_WEBUI_HOST:-127.0.0.1}"
PORT="${SCRCPY_AI_WEBUI_PORT:-8765}"
URL="http://${HOST}:${PORT}/"

cd "$ROOT"
mkdir -p "$ROOT/runs"

python_works() {
  local bin="$1"
  [[ -x "$bin" ]] || return 1
  # Reject broken venv shims / bad interpreters
  "$bin" -c "import sys; assert sys.version_info >= (3, 9)" 2>/dev/null
}

python_bin() {
  local candidates=(
    "$ROOT/.venv/bin/python"
    "/usr/bin/python3"
    "/opt/homebrew/bin/python3"
    "/usr/local/bin/python3"
  )
  local c
  for c in "${candidates[@]}"; do
    if python_works "$c"; then
      echo "$c"
      return 0
    fi
  done
  if command -v python3 >/dev/null 2>&1; then
    c="$(command -v python3)"
    if python_works "$c"; then
      echo "$c"
      return 0
    fi
  fi
  echo "No working Python 3.9+ found. Create venv:" >&2
  echo "  /usr/bin/python3 -m venv .venv && .venv/bin/pip install -r requirements.txt" >&2
  exit 1
}

already_up() {
  # Use /api/ping (no scrcpy probe) so readiness is never blocked.
  curl -sf --max-time 1 "http://${HOST}:${PORT}/api/ping" >/dev/null 2>&1
}

if ! already_up; then
  PY="$(python_bin)"
  echo "Starting WebUI with: $PY -m agent ui --host $HOST --port $PORT" >&2
  # Ensure import path
  export PYTHONPATH="$ROOT${PYTHONPATH:+:$PYTHONPATH}"
  # Fully detach from the parent (scrcpy toolbar closes waitpid on this script).
  (
    cd "$ROOT"
    export PYTHONPATH="$ROOT${PYTHONPATH:+:$PYTHONPATH}"
    exec nohup "$PY" -m agent ui --host "$HOST" --port "$PORT" \
      >>"$ROOT/runs/webui.log" 2>&1
  ) >/dev/null 2>&1 &
  disown $! 2>/dev/null || true
  for _ in $(seq 1 75); do
    if already_up; then
      break
    fi
    sleep 0.2
  done
  if ! already_up; then
    echo "WebUI failed to start. Last log:" >&2
    tail -n 80 "$ROOT/runs/webui.log" >&2 || true
    echo "Fix deps then retry: cd ai-agent && /usr/bin/python3 -m venv .venv && .venv/bin/pip install -r requirements.txt" >&2
    exit 1
  fi
fi

echo "WebUI ready: $URL" >&2
if command -v open >/dev/null 2>&1; then
  open "$URL"
elif command -v xdg-open >/dev/null 2>&1; then
  xdg-open "$URL"
else
  echo "Open: $URL"
fi
