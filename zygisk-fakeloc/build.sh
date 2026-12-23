#!/usr/bin/env bash
# Build + package the fakeloc Zygisk module.
#
# PREREQUISITE (the hard part): LSPlant must be built first. Its CMake requires
# Google's "cxx" C++23-modules toolchain (`find_package(cxx)`), which is NOT in
# the stock NDK. Build it inside LSPosed's build tree, or obtain a prebuilt
# liblsplant.a. See README.md.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
NDK="${NDK:-/Volumes/SSD4T/dev/ndk-r27c}"
ABI=arm64-v8a
API=21

TOOLCHAIN="$NDK/build/cmake/android.toolchain.cmake"
THIRD="$ROOT/third_party"
LS_PLANT_DIR="$THIRD/LSPlant"
DOBBY_DIR="$THIRD/Dobby"
ZYGISK_DIR="$THIRD/zygisk"

# 1) Compile the Java callback to a dex and embed it as a C header.
AJAR="${ANDROID_JAR:-/Volumes/SSD4T/dev/android/platforms/android-36/android.jar}"
D8="${D8:-/Volumes/SSD4T/dev/android/build-tools/36.0.0/d8}"
JAVAC="${JAVAC:-javac}"

rm -rf "$ROOT/build" && mkdir -p "$ROOT/build/classes" "$ROOT/build/dex"
"$JAVAC" -source 8 -target 8 -bootclasspath "$AJAR" \
    -d "$ROOT/build/classes" "$ROOT"/java/src/com/fakeloc/LocationHook.java
"$D8" --min-api "$API" --output "$ROOT/build/dex" \
    "$ROOT/build/classes/com/fakeloc/LocationHook.class"
( cd "$ROOT/build" && xxd -i dex/classes.dex > "$ROOT/jni/dex_bytes.h" )
sed -i '' 's/unsigned char/static const unsigned char/; s/unsigned int/static const unsigned int/' \
    "$ROOT/jni/dex_bytes.h" 2>/dev/null || true

# 2) Configure + build the module .so (arm64 only).
rm -rf "$ROOT/build/cmake" && mkdir -p "$ROOT/build/cmake"
cmake -B "$ROOT/build/cmake" -S "$ROOT/jni" \
    -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
    -DANDROID_ABI="$ABI" -DANDROID_PLATFORM="android-$API" \
    -DZYGISK_DIR="$ZYGISK_DIR" -DLS_PLANT_DIR="$LS_PLANT_DIR" -DDOBBY_DIR="$DOBBY_DIR" \
    -DCMAKE_BUILD_TYPE=Release
cmake --build "$ROOT/build/cmake" -j"$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

# 3) Package the Magisk module zip.
OUT="$ROOT/build/module"
rm -rf "$OUT" && mkdir -p "$OUT/zygisk"
cp "$ROOT/build/cmake/libfakeloc.so" "$OUT/zygisk/$ABI.so"
cp "$ROOT/module.prop" "$OUT/module.prop"
( cd "$OUT" && zip -qr "$ROOT/build/fakeloc-zygisk.zip" . )
echo "Built: $ROOT/build/fakeloc-zygisk.zip"
echo "Install with: magisk --install-module $ROOT/build/fakeloc-zygisk.zip  (then reboot)"
