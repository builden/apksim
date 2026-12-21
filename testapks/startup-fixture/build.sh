#!/bin/bash
# Rebuild the unsigned startup watchdog APK with Android SDK 36 and an NDK.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
BT="$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)"
NDK="${ANDROID_NDK_HOME:-$(ls -d "$SDK"/ndk/* | sort -V | tail -1)}"
BIN="$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)"
ANDROID_JAR="$SDK/platforms/android-36/android.jar"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
mkdir -p "$OUT/classes" "$OUT/dex"
javac --release 11 -cp "$ANDROID_JAR" -d "$OUT/classes" "$HERE/StartupApplication.java"
java -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 28 --lib "$ANDROID_JAR" --output "$OUT/dex" \
  "$OUT/classes/dev/apksim/startupfixture/StartupApplication.class"
for pair in arm64-v8a:aarch64 x86_64:x86_64; do
  abi="${pair%%:*}" arch="${pair##*:}"
  mkdir -p "$OUT/lib/$abi"
  "$BIN/clang" --target="$arch-linux-android28" -O2 -fPIC -shared -Wall -Werror -Wl,-z,max-page-size=16384 \
    -Wl,--build-id=none -o "$OUT/lib/$abi/libstartupfixture.so" "$HERE/startupfixture.c"
  "$BIN/llvm-strip" --strip-unneeded "$OUT/lib/$abi/libstartupfixture.so"
done
"$BT/aapt2" link -o "$OUT/startup-fixture.apk" -I "$ANDROID_JAR" --manifest "$HERE/AndroidManifest.xml"
(cd "$OUT/dex" && zip -q -X ../startup-fixture.apk classes.dex)
(cd "$OUT" && zip -q -X startup-fixture.apk lib/*/*.so)
mv "$OUT/startup-fixture.apk" "$HERE/"
