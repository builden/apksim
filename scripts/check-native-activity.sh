#!/bin/bash
# NativeActivity draws in its NDK window and handles touch before and after recreation.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/scripts/jdk.sh"
OUT="${OUTDIR:-$(mktemp -d)}"
mkdir -p "$OUT"
LOG="$OUT/native-activity.log"
pid=
cleanup() {
  if [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null; then
    kill "$pid" || true
    wait "$pid" || true
  fi
  if [[ -z "${OUTDIR:-}" ]]; then rm -rf "$OUT"; fi
}
trap cleanup EXIT

APKSIM_HOME="$OUT/state" APKSIM_STANDBY=0 APKSIM_LOGCAT=1 APKSIM_NO_DEFAULTS=1 APKSIM_DEVICE_PROFILE="" "$ROOT/apksim" \
  --headless --no-network --control 0 --timeout 30 --device 192x192 --status-bar off --nav-bar off --locale fr-FR \
  "$ROOT/testapks/native-activity-fixture/fixture.apk" > "$LOG" 2>&1 &
pid=$!

await_event() {
  local message="$1" count="$2" i
  for ((i = 0; i < 150; i++)); do
    if [[ "$(grep -c "^I/nativeactivityfixture: $message$" "$LOG" || true)" -ge "$count" ]]; then return; fi
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    sleep 0.1
  done
  tail -35 "$LOG" >&2
  return 1
}

await_event 'window posted' 1
await_event 'native locale fr-FR' 1
port="$(awk '/^\[apksim\] control port / { print $NF; exit }' "$LOG")"
python3 "$ROOT/scripts/drive.py" "$port" settle "shot $OUT/state/before.png" 'tap 192 192'
await_event 'touch accepted' 1
python3 "$ROOT/scripts/drive.py" "$port" settle "shot $OUT/state/touched.png" recreate
await_event 'window posted' 2
await_event 'native locale fr-FR' 2
python3 "$ROOT/scripts/drive.py" "$port" settle "shot $OUT/state/after.png" 'tap 192 192'
await_event 'touch accepted' 2
python3 "$ROOT/scripts/drive.py" "$port" settle "shot $OUT/state/after-touch.png" quit
wait "$pid"
pid=
grep -q '^I/nativeactivityfixture: native destroyed$' "$LOG"
grep -q '^I/nativeactivityfixture: native restored$' "$LOG"
cat > "$OUT/CheckPixels.java" <<'EOF'
import java.io.File;
import javax.imageio.ImageIO;

class CheckPixels {
  public static void main(String[] files) throws Exception {
    for (int index = 0; index < files.length; index++) {
      String file = files[index];
      var image = ImageIO.read(new File(file));
      int color = image.getRGB(image.getWidth() / 2, image.getHeight() / 2);
      int expected = index % 2 == 0 ? 0xff10a040 : 0xffee7420;
      if (color != expected) throw new AssertionError(file + ": unexpected pixel " + Integer.toHexString(color));
    }
  }
}
EOF
"$JDK/bin/java" "$OUT/CheckPixels.java" "$OUT/state/before.png" "$OUT/state/touched.png" "$OUT/state/after.png" "$OUT/state/after-touch.png"
echo "NativeActivity presented pixels and handled touch before and after recreation"
