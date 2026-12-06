#!/usr/bin/env bash
# Build (and optionally flash) the Strook firmware for the Waveshare ESP32-S3-Touch-LCD-3.49.
#
#   ./build.sh                     compile only; outputs in build/
#   ./build.sh /dev/cu.usbmodemXXX upload over USB (serial port path)
#   ./build.sh strook-1a2b.local   upload over Wi-Fi (OTA); needs OTA_TOKEN in firmware/secrets.h
#
# The firmware reports the version in /status and the log: env STROOK_VERSION, else `git describe --tags --always`,
# else "dev".
#
# Needs arduino-cli with the esp32:esp32 core 3.3 or newer (arduino-cli core install esp32:esp32).
# Libraries U8g2, WiFiManager, SensorLib and ArduinoJson are installed from the Library Manager.
# Besides the app image, build/strook-full.bin is written: bootloader + partitions + boot_app0 + app merged into one
# file that is flashed at offset 0x0 (`esptool write_flash 0x0 build/strook-full.bin`).
set -euo pipefail
cd "$(cd "$(dirname "$0")" && pwd)"

TARGET="${1:-}"
SKETCH="firmware"
BUILD="build"
FQBN="esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,CDCOnBoot=cdc"
U8G2_VERSION="2.36.18"
SENSORLIB_VERSION="0.3.1"
WIFIMANAGER_VERSION="2.0.17"
ARDUINOJSON_VERSION="7.4.3"

VERSION="${STROOK_VERSION:-$(git describe --tags --always 2>/dev/null || echo dev)}"

command -v arduino-cli >/dev/null || { echo "arduino-cli not found: https://arduino.github.io/arduino-cli/"; exit 1; }

arduino-cli lib install "U8g2@${U8G2_VERSION}" "WiFiManager@${WIFIMANAGER_VERSION}" "SensorLib@${SENSORLIB_VERSION}" \
  "ArduinoJson@${ARDUINOJSON_VERSION}"

arduino-cli compile --fqbn "$FQBN" \
  --build-property "compiler.cpp.extra_flags=-DFW_VERSION=\"${VERSION}\"" \
  --build-path "$BUILD" "$SKETCH"

cp "$BUILD/$SKETCH.ino.merged.bin" "$BUILD/strook-full.bin"
echo "Version: $VERSION"
echo "Built: $BUILD/$SKETCH.ino.bin (app), $BUILD/strook-full.bin (full flash image, write at 0x0)"

[[ -z "$TARGET" ]] && exit 0

if [[ "$TARGET" == /dev/* ]]; then
  arduino-cli upload --fqbn "$FQBN" --port "$TARGET" --input-dir "$BUILD" "$SKETCH"
else
  TOKEN=""
  [[ -f "$SKETCH/secrets.h" ]] && TOKEN="$(sed -n 's/^#define OTA_TOKEN "\(.*\)"/\1/p' "$SKETCH/secrets.h")"
  if [[ -z "$TOKEN" ]]; then
    echo "OTA needs OTA_TOKEN in $SKETCH/secrets.h (copy secrets.h.example); it must also be flashed on the device."
    exit 1
  fi
  echo "OTA upload to $TARGET ..."
  curl -4 -fsS --max-time 120 -H "X-Token: $TOKEN" -F "firmware=@$BUILD/$SKETCH.ino.bin" "http://$TARGET/update"
  echo
fi
echo "Uploaded to $TARGET"
