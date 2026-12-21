#!/bin/bash
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
sdk="$ANDROID_HOME"
build_tools="$(ls -d "$sdk"/build-tools/* | sort -V | tail -1)"
ndk="$sdk/ndk/29.0.14206865"
bin="$(ls -d "$ndk"/toolchains/llvm/prebuilt/*/bin | head -1)"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
for pair in arm64-v8a:aarch64 x86_64:x86_64; do
  abi=$(printf '%s' "$pair" | cut -d: -f1)
  arch=$(printf '%s' "$pair" | cut -d: -f2)
  mkdir -p "$out/lib/$abi"
  "$bin/clang" --target="$arch-linux-android29" -O2 -Wall -Werror -fPIC -shared \
    -Wl,-z,max-page-size=16384 -Wl,--build-id=none -o "$out/lib/$abi/libactivityfixture.so" "$here/activityfixture.c" -llog -landroid
  "$bin/llvm-strip" --strip-unneeded "$out/lib/$abi/libactivityfixture.so"
done
"$build_tools/aapt2" link -o "$out/fixture.apk" -I "$sdk/platforms/android-36/android.jar" --manifest "$here/AndroidManifest.xml"
(cd "$out" && zip -q -X fixture.apk lib/*/*.so)
mv "$out/fixture.apk" "$here/fixture.apk"
