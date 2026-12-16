#!/usr/bin/env bash
#
# deploy-lib.sh — shared helpers for scripts/deploy-*.sh.
#
# Sourced by the deploy scripts:
#   . "$(dirname "$0")/deploy-lib.sh"
#
# Provides:
#   set_cfg KEY VALUE      rewrite one esp_app/sdkconfig entry in place
#   disable_cfg KEY        mark a bool entry as "# KEY is not set"
#   require_idf            source ESP-IDF so idf.py is on PATH
#   detect_port            print the serial port to flash
#   build_and_flash        idf.py build && idf.py flash on the detected port
#
# Environment:
#   PORT=/dev/cu.usbserial-...   override serial port auto-detection
#   IDF_PATH=/path/to/esp-idf    override ESP-IDF location
#
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_DIR="$ROOT/esp_app"
SDKCONFIG="$APP_DIR/sdkconfig"

# set_cfg KEY VALUE — rewrite KEY=... in sdkconfig, converting a
# "# KEY is not set" line or appending when absent.  Uses awk with ENVIRON
# so URLs/credentials with '/', '&', '|' etc. are inserted verbatim.
set_cfg() {
  local key="$1" val="$2"
  if [ ! -f "$SDKCONFIG" ]; then
    echo "error: $SDKCONFIG not found — run 'idf.py menuconfig' once first" >&2
    exit 1
  fi
  KEY="$key" VAL="$val" awk '
    BEGIN { k = ENVIRON["KEY"]; v = ENVIRON["VAL"]; found = 0 }
    $0 ~ ("^" k "=") { print k "=" v; found = 1; next }
    $0 == ("# " k " is not set") { print k "=" v; found = 1; next }
    { print }
    END { if (!found) print k "=" v }
  ' "$SDKCONFIG" > "$SDKCONFIG.tmp"
  mv "$SDKCONFIG.tmp" "$SDKCONFIG"
}

# disable_cfg KEY — mark a bool entry as unset using the idiomatic
# "# KEY is not set" form (never KEY=n, which Kconfig ignores).
disable_cfg() {
  local key="$1"
  if [ ! -f "$SDKCONFIG" ]; then
    echo "error: $SDKCONFIG not found — run 'idf.py menuconfig' once first" >&2
    exit 1
  fi
  KEY="$key" awk '
    BEGIN { k = ENVIRON["KEY"]; found = 0 }
    $0 ~ ("^" k "=") { print "# " k " is not set"; found = 1; next }
    $0 == ("# " k " is not set") { print; found = 1; next }
    { print }
    END { if (!found) print "# " k " is not set" }
  ' "$SDKCONFIG" > "$SDKCONFIG.tmp"
  mv "$SDKCONFIG.tmp" "$SDKCONFIG"
}

# require_idf — source ESP-IDF so idf.py is available.
require_idf() {
  local idf="${IDF_PATH:-$HOME/Install/esp/esp-idf}"
  if [ ! -f "$idf/export.sh" ]; then
    echo "error: ESP-IDF not found at $idf (set IDF_PATH)" >&2
    exit 1
  fi
  # shellcheck disable=SC1091
  . "$idf/export.sh" >/dev/null 2>&1 || true
  if ! command -v idf.py >/dev/null 2>&1; then
    echo "error: idf.py not on PATH after sourcing $idf/export.sh" >&2
    exit 1
  fi
}

# detect_port — print the USB serial port to use, or exit 1.
detect_port() {
  if [ -n "${PORT:-}" ]; then
    echo "$PORT"
    return 0
  fi
  local p
  for p in /dev/cu.usbserial-* /dev/cu.wchusbserial* /dev/cu.SLAB_USBtoUART; do
    if [ -e "$p" ]; then
      echo "$p"
      return 0
    fi
  done
  echo "error: no USB serial port found (set PORT=/dev/cu.usbserial-...)" >&2
  return 1
}

# build_and_flash — build esp_app and flash it to the detected port.
build_and_flash() {
  local port
  port="$(detect_port)" || exit 1
  echo "[deploy] port: $port"
  echo "[deploy] building..."
  ( cd "$APP_DIR" && idf.py build )
  echo "[deploy] flashing..."
  ( cd "$APP_DIR" && idf.py -p "$port" flash )
  echo "[deploy] flashed OK"
}
