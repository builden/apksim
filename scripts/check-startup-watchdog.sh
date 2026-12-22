#!/bin/bash
# Verify the application thread is observed before the first Host turn, using a blocked ELF initializer.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${OUTDIR:-$(mktemp -d)}"
[[ -n "${OUTDIR:-}" ]] || trap 'rm -rf "$OUT"' EXIT
mkdir -p "$OUT"
APK="$ROOT/testapks/startup-fixture/startup-fixture.apk"

check() {
  local name="$1" expected="$2" code=0; shift 2
  APKSIM_HOME="$OUT/$name-state" APKSIM_STANDBY=0 "$ROOT/apksim" --headless "$@" "$APK" >"$OUT/$name.log" 2>&1 || code=$?
  if [[ "$code" != "$expected" ]] || ! grep -q '^\[apksim\] exit .*libstartupfixture.so' "$OUT/$name.log" \
      || ! grep -Eq 'active ELF initializer: libstartupfixture\.so DT_INIT_ARRAY\[[0-9]+\] at \+0x[0-9a-f]+' "$OUT/$name.log" \
      || ! grep -q 'dev.apksim.startupfixture.StartupApplication.onCreate' "$OUT/$name.log" \
      || grep -q 'first-frame ' "$OUT/$name.log"; then
    echo "FAIL $name: expected status $expected, the initializer slot and the Application stack; got $code" >&2
    head -20 "$OUT/$name.log" >&2
    return 1
  fi
  echo "startup $name: $code, initializer slot and Application stack reported"
}

check timeout 124 --anr-timeout 0 --timeout 7
check anr 11 --anr-timeout 1 --timeout 40
