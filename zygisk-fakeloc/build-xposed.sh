#!/usr/bin/env bash
# Build the fakeloc Xposed module APK (no Android Studio needed).
# Prerequisite: Xposed API jar. If api-82.jar is unavailable, the local stub
# (xposed/stub) is compiled automatically — it is enough for building the dex.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
SDK="${ANDROID_SDK_ROOT:-/Volumes/SSD4T/dev/android}"
BT="$SDK/build-tools/36.0.0"
AJAR="$SDK/platforms/android-36/android.jar"
JAVAC="${JAVAC:-javac}"
KEYTOOL="${KEYTOOL:-keytool}"

API_JAR="${XPOSED_API_JAR:-/tmp/xposed-api-82.jar}"
if [ ! -f "$API_JAR" ]; then
  echo "No Xposed API jar; compiling local stub." >&2
  rm -rf "$ROOT/build/xposed-stub"
  mkdir -p "$ROOT/build/xposed-stub"
  "$JAVAC" -source 8 -target 8 -d "$ROOT/build/xposed-stub" \
    $(find "$ROOT/xposed/stub" -name '*.java')
  API_JAR="$ROOT/build/xposed-stub"
fi

WORK="$ROOT/build/xposed-apk"
rm -rf "$WORK" && mkdir -p "$WORK/classes"

# 1) Compile + dex the module
"$JAVAC" -source 8 -target 8 -bootclasspath "$AJAR" -cp "$API_JAR" \
  -d "$WORK/classes" "$ROOT/xposed/src/com/fakeloc/xposed/MainHook.java"
"$BT/d8" --min-api 21 --lib "$AJAR" --classpath "$API_JAR" \
  --output "$WORK" "$WORK/classes"

# 2) Link manifest + assets into a base APK
"$BT/aapt2" link -o "$WORK/base.apk" -I "$AJAR" \
  --manifest "$ROOT/xposed/AndroidManifest.xml" \
  -A "$ROOT/xposed/assets" \
  --min-sdk-version 21 --target-sdk-version 34

# 3) Add classes.dex
( cd "$WORK" && cp classes.dex . && zip -q base.apk classes.dex )

# 4) Align + sign
"$BT/zipalign" -f 4 "$WORK/base.apk" "$WORK/aligned.apk"
if [ ! -f "$ROOT/build/fakeloc.keystore" ]; then
  "$KEYTOOL" -genkeypair -keystore "$ROOT/build/fakeloc.keystore" -alias fakeloc \
    -keyalg RSA -keysize 2048 -validity 10000 -storepass fakeloc \
    -dname "CN=fakeloc" >/dev/null 2>&1
fi
"$BT/apksigner" sign --ks "$ROOT/build/fakeloc.keystore" --ks-pass pass:fakeloc \
  --out "$ROOT/build/fakeloc-xposed.apk" "$WORK/aligned.apk"

echo "Built: $ROOT/build/fakeloc-xposed.apk"
echo "Install: adb install $ROOT/build/fakeloc-xposed.apk  (then enable in LSPosed + reboot)"
