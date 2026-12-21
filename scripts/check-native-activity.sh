#!/bin/bash
# NativeActivity loads the NDK entry, presents a window and restores saved state on recreation.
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

APKSIM_HOME="$OUT/state" APKSIM_STANDBY=0 APKSIM_LOGCAT=1 "$ROOT/apksim" \
  --headless --no-network --control 0 --timeout 30 --device 192x192 --status-bar off --nav-bar off \
  "$ROOT/testapks/native-activity-fixture/fixture.apk" > "$LOG" 2>&1 &
pid=$!

await_window() {
  local count="$1" i
  for ((i = 0; i < 150; i++)); do
    if [[ "$(grep -c '^I/nativeactivityfixture: window posted$' "$LOG" || true)" -ge "$count" ]]; then return; fi
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    sleep 0.1
  done
  tail -35 "$LOG" >&2
  return 1
}

await_window 1
port="$(awk '/^\[apksim\] control port / { print $NF; exit }' "$LOG")"
python3 "$ROOT/scripts/drive.py" "$port" "shot $OUT/before.png" recreate
await_window 2
python3 "$ROOT/scripts/drive.py" "$port" "shot $OUT/after.png" quit
wait "$pid"
pid=
grep -q '^I/nativeactivityfixture: native destroyed$' "$LOG"
grep -q '^I/nativeactivityfixture: native restored$' "$LOG"
cat > "$OUT/CheckPixels.java" <<'EOF'
import java.io.File;
import javax.imageio.ImageIO;

class CheckPixels {
  public static void main(String[] files) throws Exception {
    for (String file : files) {
      var image = ImageIO.read(new File(file));
      int color = image.getRGB(image.getWidth() / 2, image.getHeight() / 2);
      if (color != 0xff10a040) throw new AssertionError(file + ": unexpected pixel " + Integer.toHexString(color));
    }
  }
}
EOF
"$JDK/bin/java" "$OUT/CheckPixels.java" "$OUT/before.png" "$OUT/after.png"
echo "NativeActivity presented pixels before and after recreation"
