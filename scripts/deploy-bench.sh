#!/usr/bin/env bash
#
# deploy-bench.sh — build and flash BENCH SERVER MODE.
#
# Bench mode: after WiFi connects the device serves the HTTP server on
# port 80 (/capture, /stream, /status) and never deep-sleeps.  ESP-IDF
# power management is disabled so repeated captures work.
#
# Usage (from the repo root):
#   bash scripts/deploy-bench.sh
#
# After flashing: watch the serial monitor for
# "Network ready — IP: <ip>" and then run
#   bash scripts/capture-check.sh <ip> "WIFI 123"
#
# Environment:
#   PORT=/dev/cu.usbserial-...   override serial port auto-detection
#
set -euo pipefail
. "$(dirname "$0")/deploy-lib.sh"

echo "[bench] applying bench server configuration"
set_cfg CONFIG_APP_BENCH_SERVER_MODE y
disable_cfg CONFIG_APP_TEST_UPLOAD_MODE

require_idf
build_and_flash

echo
echo "[bench] done — device stays awake and serves the HTTP server."
echo "        serial: Network ready — IP: <ip>"
echo "        test:   bash scripts/capture-check.sh <ip> \"WIFI 123\""
