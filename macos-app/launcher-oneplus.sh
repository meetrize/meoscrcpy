#!/bin/bash
# 一加手机 — 一键投屏连接 OnePlus PJA110（默认开启 AI API）
set -euo pipefail

DEVICE_SERIAL="4eed0b60"
WINDOW_TITLE="一加手机"
# 与小米（27184）错开，便于两台同时投屏
AI_API_BIND="${SCRCPY_AI_API:-127.0.0.1:27185}"

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
RES="$ROOT/Resources"
SCRCPY_DIR="$RES/scrcpy"
AI_AGENT_DIR="$RES/ai-agent"

export PATH="/opt/homebrew/bin:/usr/local/bin:/Volumes/SSD4T/dev/android/platform-tools:${PATH:-}"
export ADB="${ADB:-}"
export SCRCPY_SERVER_PATH="${SCRCPY_SERVER_PATH:-$SCRCPY_DIR/scrcpy-server}"
export SCRCPY_ICON_DIR="${SCRCPY_ICON_DIR:-$RES}"
# Toolbar AI button → bundled open_ui.sh
export SCRCPY_AI_AGENT_DIR="${SCRCPY_AI_AGENT_DIR:-$AI_AGENT_DIR}"

find_adb() {
  if [[ -n "${ADB}" && -x "${ADB}" ]]; then
    return 0
  fi
  local candidates=(
    "/Volumes/SSD4T/dev/android/platform-tools/adb"
    "/opt/homebrew/bin/adb"
    "/usr/local/bin/adb"
    "$HOME/Library/Android/sdk/platform-tools/adb"
    "/Applications/Android Studio.app/Contents/jbr/Contents/Home/bin/adb"
  )
  local c
  for c in "${candidates[@]}"; do
    if [[ -x "$c" ]]; then
      ADB="$c"
      return 0
    fi
  done
  if command -v adb >/dev/null 2>&1; then
    ADB="$(command -v adb)"
    return 0
  fi
  return 1
}

alert() {
  local msg="$1"
  /usr/bin/osascript -e "display alert \"一加手机\" message \"${msg}\" as critical buttons {\"好\"} default button \"好\"" >/dev/null 2>&1 || true
}

notify() {
  local msg="$1"
  /usr/bin/osascript -e "display notification \"${msg}\" with title \"一加手机\"" >/dev/null 2>&1 || true
}

if ! find_adb; then
  alert "未找到 adb。请安装 Android platform-tools，或把 adb 加入 PATH。"
  exit 1
fi

if [[ ! -x "$SCRCPY_DIR/scrcpy" ]]; then
  alert "应用内缺少 scrcpy 组件，请重新打包。"
  exit 1
fi

# 确保 adb server 可用，并等待设备
"$ADB" start-server >/dev/null 2>&1 || true

if ! "$ADB" devices | awk 'NR>1 && $2=="device" {print $1}' | grep -qx "$DEVICE_SERIAL"; then
  # 若序列号不在线，尝试找一加 PJA110
  ALT="$("$ADB" devices -l | awk '/device / && /model:PJA110|product:PJA110|device:OP5943L1/ {print $1; exit}')"
  if [[ -n "${ALT:-}" ]]; then
    DEVICE_SERIAL="$ALT"
  else
    STATE="$("$ADB" -s "$DEVICE_SERIAL" get-state 2>/dev/null || true)"
    if [[ "$STATE" == "unauthorized" ]]; then
      alert "手机已连接，但未授权 USB 调试。请在手机上点击「允许」。"
    else
      alert "未检测到一加手机 PJA110（${DEVICE_SERIAL}）。请用 USB 连接并打开 USB 调试。"
    fi
    exit 1
  fi
fi

notify "正在连接 OnePlus PJA110…"

# 默认启用 AI Control API；若调用方已传 --ai-api=... 则不重复添加
AI_ARGS=()
has_ai_api=0
for arg in "$@"; do
  case "$arg" in
    --ai-api|--ai-api=*) has_ai_api=1 ;;
  esac
done
if [[ "$has_ai_api" -eq 0 && -n "$AI_API_BIND" && "$AI_API_BIND" != "0" && "$AI_API_BIND" != "off" ]]; then
  AI_ARGS+=(--ai-api="$AI_API_BIND")
fi

# 使用本仓库修改过的 scrcpy；额外参数可从命令行传入
exec "$SCRCPY_DIR/scrcpy" \
  -s "$DEVICE_SERIAL" \
  --window-title="$WINDOW_TITLE" \
  --stay-awake \
  "${AI_ARGS[@]}" \
  "$@"
