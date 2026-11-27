#!/usr/bin/env bash
#
# capture-check.sh — ESP32-CAM bench capture verification test.
#
# Fetches one flash-filled JPEG from the device's /capture endpoint and
# saves it to a FIXED local path, overwriting whatever was there before
# (each run replaces the previous image — no accumulation).
#
# The calling agent then reads the saved image with its vision tool and
# verifies the expected text is legible.  That read-back is the pass
# criterion: if the agent can read the text, the exposure/quality fix is
# verified on hardware.
#
# Usage:
#   bash scripts/capture-check.sh <ip-or-host> [expected-text]
#
#   <ip-or-host>    Device IP (from the serial monitor "Network ready —
#                   IP: ..." line) or any resolvable hostname.
#   [expected-text] Optional.  Printed in the final instruction line as
#                   the string the agent must read from the image,
#                   e.g. "WIFI 123".
#
# Environment:
#   CAPTURE_MIN_BYTES  Minimum JPEG size in bytes (default 10000).  A
#                      washed-out white frame at VGA compresses to ~5 KB;
#                      a dim room with a small flash-lit target is mostly
#                      dark background and compresses well too, so the
#                      threshold only catches catastrophic failures —
#                      text legibility is judged by the agent, not by size.
#
# Exit codes:
#   0  image fetched and validated
#   1  device unreachable, HTTP error (capture failed on device),
#      or validation failed
#
# Dim-room notes (flash is the primary light source):
#   • Matte paper only — glossy paper glares under the flash.
#   • Keep the text inside the flash cone (~30–50 cm, centered).
#   • If the first capture is dark or grainy, just re-run the script:
#     AE converges across flash cycles and each run replaces the image.
#
set -euo pipefail

HOST="${1:-}"
EXPECTED="${2:-}"
MIN_BYTES="${CAPTURE_MIN_BYTES:-10000}"

if [ -z "$HOST" ]; then
  echo "usage: bash scripts/capture-check.sh <ip-or-host> [expected-text]" >&2
  exit 1
fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="$ROOT/.agent/verify"
OUT="$OUT_DIR/capture.jpg"
URL="http://$HOST/capture"

mkdir -p "$OUT_DIR"

echo "→ fetching $URL (flash fill + 2.5 s AE warmup on device — allow ~5 s)"
if ! curl -fsS -m 20 -o "$OUT" "$URL"; then
  echo "FAIL: could not fetch $URL" >&2
  echo "      device unreachable, or /capture replied 5xx (frame grab failed)" >&2
  exit 1
fi

# ── Validation ──────────────────────────────────────────────────────────────

KIND="$(file -b "$OUT")"
case "$KIND" in
  *JPEG*) ;;
  *)
    echo "FAIL: $OUT is not a JPEG (file says: $KIND)" >&2
    exit 1
    ;;
esac

BYTES=$(wc -c < "$OUT" | tr -d ' ')
if [ "$BYTES" -lt "$MIN_BYTES" ]; then
  echo "FAIL: image only $BYTES bytes (< $MIN_BYTES). Likely a blank/" >&2
  echo "      washed-out frame. Re-run; if it persists, see the dim-room" >&2
  echo "      contingency ladder in the plan (target aim, warmup, AE level)." >&2
  exit 1
fi

DIM="$(sips -g pixelWidth -g pixelHeight "$OUT" 2>/dev/null \
       | awk '/pixelWidth|pixelHeight/{printf "%s%s", $2, (c++==0?"x":"")}')"

# ── Report ──────────────────────────────────────────────────────────────────

KB=$(( (BYTES + 512) / 1024 ))
echo "✓ capture saved: .agent/verify/capture.jpg  ($KB KB, ${DIM:-?})"
echo "  (replaces any previous image — fixed path, one file only)"

if [ -n "$EXPECTED" ]; then
  echo "→ AGENT STEP: read .agent/verify/capture.jpg with the read tool and"
  echo "  verify the text \"$EXPECTED\" is legible. PASS only on full match."
else
  echo "→ AGENT STEP: read .agent/verify/capture.jpg with the read tool and"
  echo "  report every character you can distinguish."
fi
