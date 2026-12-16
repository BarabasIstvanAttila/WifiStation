#!/usr/bin/env bash
#
# deploy-test.sh — build and flash TEST UPLOAD MODE for the Docker server.
#
# Test mode: the device captures a flash-lit JPEG and POSTs it to the
# Docker upload server every 60 s, for 10 successful uploads (counted in
# RTC memory across deep sleeps), then idles with 1-hour sleeps.
#
# Usage (from the repo root):
#   bash scripts/deploy-test.sh <server-url> [username] [password]
#
#   server-url  Base URL of the Docker upload server, e.g.
#               http://<NAS-IP>:13379   (the /upload path is appended;
#               a URL already ending in /upload is used as-is).
#               May also be supplied via the NAS_URL env var.
#   username    HTTP basic-auth user (default: admin)
#   password    HTTP basic-auth password (default: password)
#
# The endpoint and credentials are written to the git-ignored
# esp_app/sdkconfig — never committed.
#
# Environment:
#   PORT=/dev/cu.usbserial-...   override serial port auto-detection
#   NAS_URL=http://<NAS-IP>:13379   alternative to the first argument
#
set -euo pipefail
. "$(dirname "$0")/deploy-lib.sh"

SERVER_URL="${1:-${NAS_URL:-}}"
USERNAME="${2:-admin}"
PASSWORD="${3:-password}"

if [ -z "$SERVER_URL" ]; then
  echo "usage: bash scripts/deploy-test.sh <server-url> [username] [password]" >&2
  echo "       e.g. bash scripts/deploy-test.sh http://192.168.1.50:13379" >&2
  exit 1
fi

# Normalise: strip trailing slash, append /upload unless already present.
SERVER_URL="${SERVER_URL%/}"
case "$SERVER_URL" in
  */upload) ENDPOINT="$SERVER_URL" ;;
  *)        ENDPOINT="$SERVER_URL/upload" ;;
esac

echo "[test] upload endpoint: $ENDPOINT (user: $USERNAME)"
set_cfg CONFIG_APP_UPLOAD_ENDPOINT_URL "\"$ENDPOINT\""
set_cfg CONFIG_APP_UPLOAD_METHOD_POST y
disable_cfg CONFIG_APP_UPLOAD_METHOD_PUT
set_cfg CONFIG_APP_UPLOAD_USERNAME "\"$USERNAME\""
set_cfg CONFIG_APP_UPLOAD_PASSWORD "\"$PASSWORD\""
set_cfg CONFIG_APP_TEST_UPLOAD_MODE y
set_cfg CONFIG_APP_TEST_UPLOAD_INTERVAL_S 60
set_cfg CONFIG_APP_TEST_UPLOAD_MAX_COUNT 10
disable_cfg CONFIG_APP_BENCH_SERVER_MODE

require_idf
build_and_flash

echo
echo "[test] done — device will upload every 60 s, 10 times, then idle."
echo "       watch the serial monitor for 'TEST MODE: upload N/10'"
