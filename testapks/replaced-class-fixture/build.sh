#!/bin/bash
# Rebuilds the fixture's Java code (D8, aapt2) and native window probe (Android NDK). The unsigned APKs are committed so
# scripts/replaced-class-check.sh needs no Android SDK. The test APK uses the runtime's JUnit (work/lib: scripts/setup.sh).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
BT="$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)"
ANDROID_JAR="$SDK/platforms/android-36/android.jar"
NDK="${ANDROID_NDK_HOME:-$(ls -d "$SDK"/ndk/* | sort -V | tail -1)}"
BIN="$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
ROOT="$(cd "$HERE/../.." && pwd)"
javac --release 11 -nowarn -cp "$ANDROID_JAR" -d "$OUT/classes" $(find "$HERE/src" -name "*.java")
(cd "$OUT/classes" && jar cf "$OUT/in.jar" .)
mkdir -p "$OUT/dex"
java -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 26 --lib "$ANDROID_JAR" --output "$OUT/dex" "$OUT/in.jar"
package() {  # MANIFEST APK
  "$BT/aapt2" link -o "$OUT/$2" -I "$ANDROID_JAR" --manifest "$1"
  (cd "$OUT/dex" && zip -q -X "$OUT/$2" classes.dex)
}
package "$HERE/AndroidManifest.xml" replaced-class-fixture.apk
for pair in arm64-v8a:aarch64 x86_64:x86_64; do
  abi="${pair%%:*}" arch="${pair##*:}"
  mkdir -p "$OUT/lib/$abi"
  "$BIN/clang" --target="$arch-linux-android26" -O2 -fPIC -shared -Wall -Werror -Wl,-z,max-page-size=16384 \
    -o "$OUT/lib/$abi/libwindowfixture.so" "$HERE/windowfixture.c" -landroid -ldl
  "$BIN/clang" --target="$arch-linux-android26" -O2 -fPIC -shared -Wall -Werror -Wl,-z,max-page-size=16384 \
    -o "$OUT/lib/$abi/libeglfixture.so" "$HERE/eglfixture.c" -landroid -lEGL -lGLESv3
  "$BIN/llvm-strip" --strip-unneeded "$OUT/lib/$abi/libwindowfixture.so" "$OUT/lib/$abi/libeglfixture.so"
done
(cd "$OUT" && zip -q -X replaced-class-fixture.apk lib/*/*.so)
# The test APK: its own class only.
javac --release 11 -nowarn -cp "$ANDROID_JAR:$OUT/classes:$ROOT/work/lib/junit-4.13.2.jar:$ROOT/work/lib/monitor-1.8.0.jar" \
  -d "$OUT/testclasses" $(find "$HERE/test/src" -name "*.java")
(cd "$OUT/testclasses" && jar cf "$OUT/test.jar" .)
rm -f "$OUT/dex/classes.dex"
java -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 28 --lib "$ANDROID_JAR" --classpath "$OUT/in.jar" \
  --output "$OUT/dex" "$OUT/test.jar"
package "$HERE/test/AndroidManifest.xml" replaced-class-fixture-test.apk
for apk in replaced-class-fixture.apk replaced-class-fixture-test.apk; do
  mv "$OUT/$apk" "$HERE/$apk"
  echo "wrote $apk, build-tools $(basename "$BT")"
done
