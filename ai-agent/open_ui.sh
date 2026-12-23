#!/usr/bin/env bash
# Start the AI WebUI if needed, then open it in the default browser.
# Optional: SCRCPY_AI_API_URL=http://127.0.0.1:PORT binds the UI to that phone window.
# If the preferred WebUI port is occupied by something else, try the next free ports.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
HOST="${SCRCPY_AI_WEBUI_HOST:-127.0.0.1}"
PREFERRED_PORT="${SCRCPY_AI_WEBUI_PORT:-8765}"
PORT_TRIES="${SCRCPY_AI_WEBUI_PORT_TRIES:-20}"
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

is_our_webui() {
  # Use /api/ping (no scrcpy probe) so readiness is never blocked.
  local p="$1"
  curl -sf --max-time 1 "http://${HOST}:${p}/api/ping" >/dev/null 2>&1
}

port_in_use() {
  local p="$1"
  if command -v lsof >/dev/null 2>&1; then
    lsof -nP -iTCP:"$p" -sTCP:LISTEN >/dev/null 2>&1
    return $?
  fi
  # Fallback when lsof is unavailable: successful connect => occupied.
  if [[ -n "${BASH_VERSION:-}" ]]; then
    (echo >/dev/tcp/"$HOST"/"$p") >/dev/null 2>&1
    return $?
  fi
  return 1
}

# Prefer an already-running WebUI near the preferred port; otherwise first free port.
pick_port() {
  local i p
  local tries="$PORT_TRIES"
  if ! [[ "$tries" =~ ^[1-9][0-9]*$ ]]; then
    tries=20
  fi

  for (( i = 0; i < tries; i++ )); do
    p=$((PREFERRED_PORT + i))
    if is_our_webui "$p"; then
      echo "$p"
      return 0
    fi
  done

  for (( i = 0; i < tries; i++ )); do
    p=$((PREFERRED_PORT + i))
    if ! port_in_use "$p"; then
      if (( i > 0 )); then
        echo "Preferred port ${PREFERRED_PORT} busy; using ${p}" >&2
      fi
      echo "$p"
      return 0
    fi
    if (( i == 0 )); then
      echo "Port ${p} is in use by another process; trying next ports..." >&2
    fi
  done

  echo "No free WebUI port in ${PREFERRED_PORT}..$((PREFERRED_PORT + tries - 1))" >&2
  return 1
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

PORT="$(pick_port)"
BASE_URL="http://${HOST}:${PORT}/"
OPEN_PATH="${SCRCPY_AI_OPEN_PATH:-/}"
OPEN_URL="${BASE_URL%/}${OPEN_PATH}"
if [[ -n "$API_URL" ]]; then
  OPEN_URL="${OPEN_URL}?api=$(urlencode "$API_URL")"
fi

if ! is_our_webui "$PORT"; then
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
    # Python may still bump the port on a rare race; we re-discover below.
    exec nohup "$PY" -m agent ui --host "$HOST" --port "$PORT" \
      --port-tries "$PORT_TRIES" \
      >>"$ROOT/runs/webui.log" 2>&1
  ) >/dev/null 2>&1 &
  disown $! 2>/dev/null || true

  ready_port=""
  for _ in $(seq 1 75); do
    for (( i = 0; i < PORT_TRIES; i++ )); do
      cand=$((PREFERRED_PORT + i))
      if is_our_webui "$cand"; then
        ready_port="$cand"
        break 2
      fi
    done
    sleep 0.2
  done
  if [[ -z "$ready_port" ]]; then
    echo "WebUI failed to start. Last log:" >&2
    tail -n 80 "$ROOT/runs/webui.log" >&2 || true
    echo "Fix deps then retry:" >&2
    echo "  /usr/bin/python3 -m venv \"$USER_VENV\" && \"$USER_VENV/bin/pip\" install -r \"$ROOT/requirements.txt\"" >&2
    exit 1
  fi
  if [[ "$ready_port" != "$PORT" ]]; then
    echo "WebUI bound ${ready_port} (requested ${PORT})" >&2
    PORT="$ready_port"
    BASE_URL="http://${HOST}:${PORT}/"
    OPEN_URL="${BASE_URL%/}${OPEN_PATH}"
    if [[ -n "$API_URL" ]]; then
      OPEN_URL="${OPEN_URL}?api=$(urlencode "$API_URL")"
    fi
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
