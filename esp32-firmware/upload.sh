#!/usr/bin/env bash
# Flash the firmware built by build.sh to the ESP32-S3.
#
# Usage:
#   ./upload.sh <port>        e.g. ./upload.sh /dev/cu.wchusbserial5A7B0123451
#   ./upload.sh --list        show connected serial ports
#   ./upload.sh <port> --sketch board_check   flash the board-check program (default: the controller)
#   ./upload.sh <port> --erase  erase the whole flash first (all saved settings), then flash
#
# Use the board's COM/UART USB port (not the "USB" one). On a Mac the port is
# /dev/cu.wchusbserial... or /dev/cu.usbserial...; on Windows/Git Bash, COM3 etc.
# If the upload can't connect: hold BOOT, tap RST, release BOOT, then retry.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$HERE/build"
FQBN="esp32:esp32:esp32s3:FlashSize=8M,PartitionScheme=default_8MB,PSRAM=disabled,CDCOnBoot=default,DebugLevel=info"

find_cli() {
  if command -v arduino-cli >/dev/null 2>&1; then
    command -v arduino-cli; return
  fi
  local c
  for c in \
    "/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli" \
    "$HOME/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli" \
    "/opt/arduino-ide/resources/app/lib/backend/resources/arduino-cli"; do
    [[ -x "$c" ]] && { echo "$c"; return; }
  done
  return 1
}

CLI="$(find_cli)" || {
  echo "arduino-cli not found. Install it with 'brew install arduino-cli' or install Arduino IDE 2." >&2
  exit 1
}
CLI_ARGS=()
[[ -f "$HOME/.arduinoIDE/arduino-cli.yaml" ]] && CLI_ARGS+=(--config-file "$HOME/.arduinoIDE/arduino-cli.yaml")
cli() { "$CLI" "${CLI_ARGS[@]+"${CLI_ARGS[@]}"}" "$@"; }

if [[ $# -lt 1 || "$1" == "-h" || "$1" == "--help" ]]; then
  sed -n '2,11p' "$0"
  echo
  echo "Connected ports:"
  cli board list || true
  exit 1
fi

if [[ "$1" == "--list" ]]; then
  cli board list
  exit 0
fi

# Arguments in any order: <port> and optionally --sketch <name> (default: vfd_controller).
PORT=""
NAME="vfd_controller"
ERASE=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --sketch) NAME="${2:?--sketch needs a name, e.g. board_check}"; shift ;;
    --erase) ERASE=1 ;;
    -*) echo "Unknown option: $1" >&2; exit 2 ;;
    *) PORT="$1" ;;
  esac
  shift
done
[[ -n "$PORT" ]] || { echo "Give the serial port, e.g. ./upload.sh /dev/cu.wchusbserial..." >&2; exit 2; }
if [[ "$NAME" != "vfd_controller" ]]; then BUILD_DIR="$HERE/build-$NAME"; fi
[[ "$NAME" == "board_check" ]] && FQBN="${FQBN/FlashSize=8M,PartitionScheme=default_8MB/FlashSize=4M}"

if [[ ! -f "$BUILD_DIR/$NAME.ino.bin" ]]; then
  echo "No build found in $BUILD_DIR. Run ./build.sh$([[ $NAME != vfd_controller ]] && echo " --sketch $NAME") first." >&2
  exit 1
fi

if [[ "$PORT" == /dev/* && ! -e "$PORT" ]]; then
  echo "Port $PORT does not exist. Connected ports:" >&2
  cli board list >&2 || true
  exit 1
fi

if [[ "$ERASE" == 1 ]]; then
  FQBN="$FQBN,EraseFlash=all"
  echo "==> Erasing the whole flash (token, WiFi, drive choice and saved settings are cleared)"
fi
echo "==> Uploading $BUILD_DIR to $PORT"
cli upload --fqbn "$FQBN" --port "$PORT" --input-dir "$BUILD_DIR"

echo
if [[ "$NAME" == "vfd_controller" ]]; then
  echo "Upload OK. The ESP32 resets and starts the VFD-Control hotspot."
else
  echo "Upload OK. Open the serial port at 115200 to read the report; the LED shows the result."
fi
