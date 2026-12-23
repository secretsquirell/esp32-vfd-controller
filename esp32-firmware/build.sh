#!/usr/bin/env bash
# Compile the VFD controller firmware with arduino-cli.
#
# Usage:
#   ./build.sh            compile
#   ./build.sh --setup    install the ESP32 core and libraries first, then compile
#   ./build.sh --clean    delete the previous build output first
#   ./build.sh --sketch board_check   build the board-check program (default: the controller)
#
# Output goes to esp32-firmware/build/ (upload.sh flashes from there).
# Uses the arduino-cli on your PATH, or the one bundled inside Arduino IDE 2.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NAME="vfd_controller"

# ESP32-S3 DevKitC-1 style board. Built for 8 MB flash, which also runs on 16 MB boards (a 16 MB
# build refuses to start on an 8 MB board: "Detected size(8192k) smaller..."). PSRAM is left off (the firmware does not use it, and a
# PSRAM type mismatch hangs the board at boot). USB CDC On Boot disabled so Serial goes to the
# COM/UART port. DebugLevel=info prints the core's own start-up messages there too.
# PartitionScheme=default_8MB: 3 MB for the program and 1.5 MB of file storage (uploaded drive files).
FQBN="esp32:esp32:esp32s3:FlashSize=8M,PartitionScheme=default_8MB,PSRAM=disabled,CDCOnBoot=default,DebugLevel=info"
CORE_URL="https://espressif.github.io/arduino-esp32/package_esp32_index.json"
LIBS=("ArduinoJson@7.4.2" "Adafruit SSD1306" "Adafruit GFX Library")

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
  echo "arduino-cli not found." >&2
  echo "Install it with 'brew install arduino-cli', or install Arduino IDE 2 in /Applications." >&2
  exit 1
}

# Share Arduino IDE 2's settings (sketchbook / libraries location) when present.
CLI_ARGS=()
[[ -f "$HOME/.arduinoIDE/arduino-cli.yaml" ]] && CLI_ARGS+=(--config-file "$HOME/.arduinoIDE/arduino-cli.yaml")
cli() { "$CLI" "${CLI_ARGS[@]+"${CLI_ARGS[@]}"}" "$@"; }

SETUP=0
CLEAN=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --setup) SETUP=1 ;;
    --clean) CLEAN=1 ;;
    --sketch) NAME="${2:?--sketch needs a name, e.g. board_check}"; shift ;;
    -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
  shift
done
SKETCH="$HERE/$NAME"
[[ -f "$SKETCH/$NAME.ino" ]] || { echo "No sketch $SKETCH/$NAME.ino" >&2; exit 2; }
if [[ "$NAME" == "vfd_controller" ]]; then BUILD_DIR="$HERE/build"; else BUILD_DIR="$HERE/build-$NAME"; fi
# The board check is built for 4 MB so it starts on any board.
[[ "$NAME" == "board_check" ]] && FQBN="${FQBN/FlashSize=8M,PartitionScheme=default_8MB/FlashSize=4M}"
[[ $CLEAN -eq 1 ]] && rm -rf "$BUILD_DIR"

if [[ $SETUP -eq 1 ]]; then
  echo "==> Installing ESP32 core and libraries"
  cli core update-index --additional-urls "$CORE_URL"
  cli core install esp32:esp32 --additional-urls "$CORE_URL"
  cli lib update-index
  for lib in "${LIBS[@]}"; do cli lib install "$lib"; done
fi

if ! cli core list | grep -q '^esp32:esp32'; then
  echo "ESP32 core is not installed. Run: ./build.sh --setup" >&2
  exit 1
fi

if [[ "$NAME" == "vfd_controller" ]]; then
  # Build every drive file in drives/ into the firmware (drive_def.h); the drive is chosen at run time.
  python3 "$HERE/../tools/drive_tool.py" embed || { echo "Fix the drive file, then build again." >&2; exit 1; }

  # Firmware version, shown on the web page and in the log: FIRMWARE_VERSION from the environment
  # (GitHub sets the release number, e.g. 0.5), or for your own builds the next release number with
  # "-dev"; then the git commit, and "+changes" if files were edited since.
  ver="${FIRMWARE_VERSION:-$(python3 "$HERE/../tools/release.py" version 2>/dev/null || echo 0.0)-dev}"
  if sha=$(git -C "$HERE" rev-parse --short=7 HEAD 2>/dev/null); then
    ver="$ver ($sha"
    [[ -n "$(git -C "$HERE/.." status --porcelain --untracked-files=no -- esp32-firmware drives 2>/dev/null)" ]] && ver="$ver+changes"
    ver="$ver)"
  fi
  line="#define FIRMWARE_VERSION \"$ver\""
  vh="$HERE/vfd_controller/version.h"
  # Only rewrite it when it changes, so an unchanged sketch isn't recompiled.
  [[ "$(cat "$vh" 2>/dev/null)" == "$line" ]] || echo "$line" > "$vh"
  echo "==> Firmware version: $ver"
fi

echo "==> Compiling $SKETCH"
echo "    board: $FQBN"
cli compile --fqbn "$FQBN" --output-dir "$BUILD_DIR" --warnings default "$SKETCH"

echo
echo "Build OK: $BUILD_DIR/$NAME.ino.bin"
if [[ "$NAME" == "vfd_controller" ]]; then
  echo "Flash it with: ./upload.sh <port>   (list ports with: ./upload.sh --list)"
else
  echo "Flash it with: ./upload.sh <port> --sketch $NAME"
fi
