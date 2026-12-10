#!/usr/bin/env bash
# 用本仓库已编译的 scrcpy（BUILDDIR，默认 x）打包「小米手机.app」
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILDDIR="${1:-$ROOT/x}"
OUT_DIR="$ROOT/macos-app"
APP="$OUT_DIR/小米手机.app"
INSTALL_DIR="${INSTALL_DIR:-$HOME/Applications}"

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

cp "$OUT_DIR/Info.plist" "$APP/Contents/Info.plist"
cp "$OUT_DIR/launcher.sh" "$APP/Contents/MacOS/小米手机"
chmod +x "$APP/Contents/MacOS/小米手机"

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

# App 图标
if [[ -f /tmp/AppIcon2.icns ]]; then
  cp /tmp/AppIcon2.icns "$APP/Contents/Resources/AppIcon.icns"
elif [[ -f "$ROOT/app/data/scrcpy.png" ]]; then
  sips -s format icns "$ROOT/app/data/scrcpy.png" --out "$APP/Contents/Resources/AppIcon.icns" >/dev/null
fi

# 清理下载残留
rm -f "$OUT_DIR/scrcpy-macos.tar.gz"
rm -rf "$OUT_DIR"/scrcpy-macos-*

# 安装到 ~/Applications（可双击 / Spotlight）
mkdir -p "$INSTALL_DIR"
rm -rf "$INSTALL_DIR/小米手机.app"
cp -R "$APP" "$INSTALL_DIR/小米手机.app"

# 刷新 Launch Services 图标/名称
/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister \
  -f "$INSTALL_DIR/小米手机.app" >/dev/null 2>&1 || true

echo "已生成: $APP"
echo "已安装: $INSTALL_DIR/小米手机.app"
echo "双击「小米手机」即可连接设备 64e9b4e6（Xiaomi 13 Ultra）"
