#!/usr/bin/env bash
# Start the AI WebUI if needed, then open it in the default browser.
# Optional: SCRCPY_AI_API_URL=http://127.0.0.1:PORT binds the UI to that phone window.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
HOST="${SCRCPY_AI_WEBUI_HOST:-127.0.0.1}"
PORT="${SCRCPY_AI_WEBUI_PORT:-8765}"
BASE_URL="http://${HOST}:${PORT}/"
API_URL="${SCRCPY_AI_API_URL:-}"
USER_VENV="${SCRCPY_AI_VENV:-$HOME/Library/Application Support/scrcpy/ai-agent-venv}"

cd "$ROOT"
mkdir -p "$ROOT/runs"

python_works() {
  local bin="$1"
  [[ -x "$bin" ]] || return 1
  # Reject broken venv shims / bad interpreters
  "$bin" -c "import sys; assert sys.version_info >= (3, 9)" 2>/dev/null || return 1
  # WebUI imports tomli (or stdlib tomllib on 3.11+)
  "$bin" -c "import importlib; importlib.import_module('tomli' if __import__('sys').version_info < (3, 11) else 'tomllib')" 2>/dev/null
}

ensure_user_venv() {
  local py_sys=""
  local c
  for c in /usr/bin/python3 /opt/homebrew/bin/python3 /usr/local/bin/python3; do
    if [[ -x "$c" ]] && "$c" -c "import sys; assert sys.version_info >= (3, 9)" 2>/dev/null; then
      py_sys="$c"
      break
    fi
  done
  if [[ -z "$py_sys" ]]; then
    return 1
  fi

  if [[ ! -x "$USER_VENV/bin/python" ]]; then
    echo "Creating AI venv at: $USER_VENV" >&2
    mkdir -p "$(dirname "$USER_VENV")"
    "$py_sys" -m venv "$USER_VENV"
  fi
  # Always make sure deps are present (fast no-op when already installed).
  "$USER_VENV/bin/pip" install -q -r "$ROOT/requirements.txt" \
    >>"$ROOT/runs/webui.log" 2>&1 || return 1
  python_works "$USER_VENV/bin/python"
}

python_bin() {
  local candidates=(
    "$ROOT/.venv/bin/python"
    "$USER_VENV/bin/python"
    "/opt/homebrew/bin/python3"
    "/usr/local/bin/python3"
    "/usr/bin/python3"
  )
  local c
  for c in "${candidates[@]}"; do
    if python_works "$c"; then
      echo "$c"
      return 0
    fi
  done

  # Packaged app excludes .venv — bootstrap a user-level one once.
  if ensure_user_venv; then
    echo "$USER_VENV/bin/python"
    return 0
  fi

  if command -v python3 >/dev/null 2>&1; then
    c="$(command -v python3)"
    if python_works "$c"; then
      echo "$c"
      return 0
    fi
  fi
  echo "No working Python env with AI deps. Tried:" >&2
  echo "  $ROOT/.venv" >&2
  echo "  $USER_VENV" >&2
  echo "Create one manually:" >&2
  echo "  /usr/bin/python3 -m venv \"$USER_VENV\" && \"$USER_VENV/bin/pip\" install -r \"$ROOT/requirements.txt\"" >&2
  exit 1
}

already_up() {
  # Use /api/ping (no scrcpy probe) so readiness is never blocked.
  curl -sf --max-time 1 "http://${HOST}:${PORT}/api/ping" >/dev/null 2>&1
}

urlencode() {
  # Minimal encoder for API URL query value.
  local s="$1"
  local out="" i c hex
  for (( i = 0; i < ${#s}; i++ )); do
    c="${s:i:1}"
    case "$c" in
      [a-zA-Z0-9.~_-]) out+="$c" ;;
      *) printf -v hex '%%%02X' "'$c"; out+="$hex" ;;
    esac
  done
  printf '%s' "$out"
}

OPEN_URL="$BASE_URL"
if [[ -n "$API_URL" ]]; then
  OPEN_URL="${BASE_URL}?api=$(urlencode "$API_URL")"
fi

if ! already_up; then
  PY="$(python_bin)"
  echo "Starting WebUI with: $PY -m agent ui --host $HOST --port $PORT" >&2
  # Ensure import path + optional per-window AI API target for the new process.
  export PYTHONPATH="$ROOT${PYTHONPATH:+:$PYTHONPATH}"
  if [[ -n "$API_URL" ]]; then
    export SCRCPY_AI_API_URL="$API_URL"
  fi
  # Fully detach from the parent (scrcpy toolbar must not wait on WebUI).
  (
    cd "$ROOT"
    export PYTHONPATH="$ROOT${PYTHONPATH:+:$PYTHONPATH}"
    if [[ -n "$API_URL" ]]; then
      export SCRCPY_AI_API_URL="$API_URL"
    fi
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
    echo "Fix deps then retry:" >&2
    echo "  /usr/bin/python3 -m venv \"$USER_VENV\" && \"$USER_VENV/bin/pip\" install -r \"$ROOT/requirements.txt\"" >&2
    exit 1
  fi
elif [[ -n "$API_URL" ]]; then
  # WebUI already running — retarget it to this phone window before opening.
  curl -sf --max-time 2 -X POST "http://${HOST}:${PORT}/api/target" \
    -H 'Content-Type: application/json' \
    -d "{\"base_url\":\"${API_URL}\"}" >/dev/null 2>&1 || true
fi

echo "WebUI ready: $OPEN_URL" >&2
if command -v open >/dev/null 2>&1; then
  open "$OPEN_URL"
elif command -v xdg-open >/dev/null 2>&1; then
  xdg-open "$OPEN_URL"
else
  echo "Open: $OPEN_URL"
fi
