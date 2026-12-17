#!/usr/bin/env bash
#
# deploy-prod.sh — build and flash PRODUCTION MODE.
#
# Production mode: wakes daily, uploads one flash-lit capture only within the
# last APP_UPLOAD_WINDOW_DAYS days of the month, then deep-sleeps until the
# next APP_DAILY_CHECK_HOUR:APP_DAILY_CHECK_MINUTE check.  Bench server mode
# and test upload mode are both forced off.
#
# Usage (from the repo root):
#   bash scripts/deploy-prod.sh
#
# Before deploying, make sure the real upload endpoint is configured in the
# git-ignored esp_app/sdkconfig (or via `cd esp_app && idf.py menuconfig`).
#
# Environment:
#   PORT=/dev/cu.usbserial-...   override serial port auto-detection
#
set -euo pipefail
. "$(dirname "$0")/deploy-lib.sh"

echo "[prod] applying production configuration"
disable_cfg CONFIG_APP_BENCH_SERVER_MODE
disable_cfg CONFIG_APP_TEST_UPLOAD_MODE

# cfg_val KEY — print the unquoted value of KEY=... from sdkconfig.
cfg_val() {
  KEY="$1" awk -F= '
    BEGIN { k = ENVIRON["KEY"] }
    $0 ~ ("^" k "=") {
      v = $0
      sub("^[^=]*=", "", v)
      gsub(/^"|"$/, "", v)
      print v
      exit
    }
  ' "$SDKCONFIG"
}

# ── Sanity checks (warn only — never print credentials) ─────────────────────
SSID="$(cfg_val CONFIG_APP_WIFI_SSID)"
case "$SSID" in
  ""|myssid|your-*|*CHANGE*|*placeholder*)
    echo "[prod] WARNING: WiFi SSID looks unset or placeholder — edit esp_app/sdkconfig or run idf.py menuconfig" >&2
    ;;
esac

ENDPOINT="$(cfg_val CONFIG_APP_UPLOAD_ENDPOINT_URL)"
case "$ENDPOINT" in
  ""|*your-bucket*|*example*|*presigned-params*)
    echo "[prod] WARNING: upload endpoint is unset or the template placeholder — uploads will fail" >&2
    ;;
esac

USERNAME="$(cfg_val CONFIG_APP_UPLOAD_USERNAME)"
if [ -z "$USERNAME" ]; then
  echo "[prod] NOTE: upload username is empty — no Basic Auth header will be sent" >&2
fi

require_idf
build_and_flash

CHECK_HOUR="$(cfg_val CONFIG_APP_DAILY_CHECK_HOUR)"
CHECK_MIN="$(cfg_val CONFIG_APP_DAILY_CHECK_MINUTE)"
WINDOW_DAYS="$(cfg_val CONFIG_APP_UPLOAD_WINDOW_DAYS)"
echo
echo "[prod] done — production build flashed."
echo "       schedule: daily check at ${CHECK_HOUR:-0}:${CHECK_MIN:-00}, upload window = last ${WINDOW_DAYS:-?} day(s) of the month"
echo "       serial monitor: idf.py -p <port> monitor (expect no BENCH/TEST banner)"
