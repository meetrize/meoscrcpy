#!/usr/bin/env bash
# Open the virtual-GPS map page (served by the WebUI) bound to this phone window.
# Reuses open_ui.sh, but opens /map instead of the main WebUI.
set -euo pipefail

export SCRCPY_AI_OPEN_PATH="/map"
exec "$(cd "$(dirname "$0")" && pwd)/open_ui.sh"
