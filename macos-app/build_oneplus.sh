#!/usr/bin/env bash
# 用本仓库已编译的 scrcpy（BUILDDIR，默认 x）打包「一加手机.app」（PJA110）
# 默认开启 AI API（27185），并捆绑 ai-agent；安装到系统 /Applications
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILDDIR="${1:-$ROOT/x}"
OUT_DIR="$ROOT/macos-app"
APP_NAME="一加手机"
APP="$OUT_DIR/${APP_NAME}.app"
INSTALL_DIR="${INSTALL_DIR:-/Applications}"

if [[ ! -x "$BUILDDIR/app/scrcpy" ]]; then
  echo "找不到已编译的 scrcpy: $BUILDDIR/app/scrcpy" >&2
  echo "请先编译，例如: meson setup x && ninja -C x" >&2
  exit 1
fi
if [[ ! -f "$BUILDDIR/server/scrcpy-server" ]]; then
  echo "找不到 scrcpy-server: $BUILDDIR/server/scrcpy-server" >&2
  exit 1
fi

echo "使用构建目录: $BUILDDIR"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS"
mkdir -p "$APP/Contents/Resources/scrcpy"

cp "$OUT_DIR/Info-oneplus.plist" "$APP/Contents/Info.plist"
cp "$OUT_DIR/launcher-oneplus.sh" "$APP/Contents/MacOS/${APP_NAME}"
chmod +x "$APP/Contents/MacOS/${APP_NAME}"

# 本应用修改过的 scrcpy
cp "$BUILDDIR/app/scrcpy" "$APP/Contents/Resources/scrcpy/scrcpy"
cp "$BUILDDIR/server/scrcpy-server" "$APP/Contents/Resources/scrcpy/scrcpy-server"
chmod +x "$APP/Contents/Resources/scrcpy/scrcpy"

# 侧栏 / 窗口图标资源（SCRCPY_ICON_DIR 指向 Resources）
cp -R "$ROOT/app/data/toolbar" "$APP/Contents/Resources/toolbar"
cp -R "$ROOT/app/data/phone_icons" "$APP/Contents/Resources/phone_icons"
cp "$ROOT/app/data/scrcpy.png" "$APP/Contents/Resources/scrcpy.png" 2>/dev/null || true
if [[ -f "$ROOT/app/data/disconnected.png" ]]; then
  cp "$ROOT/app/data/disconnected.png" "$APP/Contents/Resources/disconnected.png"
fi

# 捆绑 AI Agent（不含 venv / runs 缓存）
AI_DST="$APP/Contents/Resources/ai-agent"
mkdir -p "$AI_DST"
rsync -a --delete \
  --exclude '.venv/' \
  --exclude 'runs/' \
  --exclude '__pycache__/' \
  --exclude '*.pyc' \
  --exclude '.DS_Store' \
  --exclude 'config.toml' \
  "$ROOT/ai-agent/" "$AI_DST/"
cp "$ROOT/ai-agent/config.example.toml" "$AI_DST/config.example.toml" 2>/dev/null || true
if [[ -f "$ROOT/ai-agent/config.toml" ]]; then
  cp "$ROOT/ai-agent/config.toml" "$AI_DST/config.toml"
fi
# 一加默认连本机 27185，避免与小米 27184 冲突
if [[ -f "$AI_DST/config.toml" ]]; then
  if grep -q '^base_url' "$AI_DST/config.toml"; then
    sed -i '' 's|^base_url *=.*|base_url = "http://127.0.0.1:27185"|' "$AI_DST/config.toml"
  else
    printf '\nbase_url = "http://127.0.0.1:27185"\n' >> "$AI_DST/config.toml"
  fi
elif [[ -f "$AI_DST/config.example.toml" ]]; then
  cp "$AI_DST/config.example.toml" "$AI_DST/config.toml"
  sed -i '' 's|^base_url *=.*|base_url = "http://127.0.0.1:27185"|' "$AI_DST/config.toml"
fi
chmod +x "$AI_DST/open_ui.sh" 2>/dev/null || true
mkdir -p "$AI_DST/static/toolbar"
cp -R "$ROOT/app/data/toolbar/." "$AI_DST/static/toolbar/"

# App 图标
if [[ -f /tmp/AppIcon2.icns ]]; then
  cp /tmp/AppIcon2.icns "$APP/Contents/Resources/AppIcon.icns"
elif [[ -f "$ROOT/app/data/scrcpy.png" ]]; then
  sips -s format icns "$ROOT/app/data/scrcpy.png" --out "$APP/Contents/Resources/AppIcon.icns" >/dev/null 2>&1 || true
fi

# 安装到系统 Applications（或 INSTALL_DIR）
mkdir -p "$INSTALL_DIR"
TARGET="$INSTALL_DIR/${APP_NAME}.app"
echo "安装到: $TARGET"
rm -rf "$TARGET"
cp -R "$APP" "$TARGET"

# 刷新 Launch Services 图标/名称
/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister \
  -f "$TARGET" >/dev/null 2>&1 || true

echo "已生成: $APP"
echo "已安装: $TARGET"
echo "设备: PJA110 / serial 4eed0b60"
echo "默认参数: --ai-api=127.0.0.1:27185 （可用环境变量 SCRCPY_AI_API=off 关闭）"
echo "AI Agent: $TARGET/Contents/Resources/ai-agent"
echo "双击「一加手机」即可连接设备并启用 AI 操作"
