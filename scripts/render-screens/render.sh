#!/usr/bin/env bash
# Render the firmware's screens to PNG on the desktop.
#
#   scripts/render-screens/render.sh [output dir]    (default: .pio/screens)
#
# Pictures the README uses, in docs/images/device, are refreshed as well when
# no output dir is given.
#
# Needs a C++17 compiler, zlib, ImageMagick (for the sample photo) and the
# PlatformIO libraries, which `pio pkg install` or any `pio run` downloads.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "${HERE}/../.." && pwd)"
OUT="${1:-${ROOT}/.pio/screens}"
DOCS="${ROOT}/docs/images/device"
LIBS="${ROOT}/.pio/libdeps/esp12e"
GFX="${LIBS}/GFX Library for Arduino/src"
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT

if [[ ! -d "${GFX}" ]]; then
  echo "Libraries missing: run 'pio pkg install' first." >&2
  exit 1
fi

mkdir -p "${OUT}" "${WORK}/pictures"

# A generated landscape, so no real photo has to live in the repository.
magick -size 240x240 gradient:'#1b2a6b-#ff9a56' \
  -fill '#ffe9a8' -draw 'circle 165,135 165,111' \
  -fill '#3b2f63' -draw 'polygon 0,185 60,115 115,175 165,130 240,190 240,240 0,240' \
  -fill '#1d1838' -draw 'polygon 0,215 80,170 150,212 205,180 240,205 240,240 0,240' \
  -sampling-factor 4:2:0 -quality 92 "${WORK}/pictures/sample.jpg"

# The vendored decoder assumes size_t is an unsigned int, as on the ESP8266.
mkdir "${WORK}/tjpg"
cp "${ROOT}"/lib/TJpg_Decoder/*.h "${WORK}/tjpg/"
for file in TJpg_Decoder.h TJpg_Decoder.cpp; do
  sed -e 's/(unsigned int)0/nullptr/g' -e 's/unsigned int/size_t/g' "${ROOT}/lib/TJpg_Decoder/${file}" > "${WORK}/tjpg/${file}"
done

FLAGS=(-O1 -w -I"${HERE}/shim" -I"${ROOT}/include" -I"${ROOT}/lib/Logger" -I"${WORK}/tjpg"
  -I"${GFX}" -I"${LIBS}/ArduinoJson/src"
  -DTJPGD_LOAD_FFS -DSPIFFS=LittleFS -DLOG_COMPILE_LEVEL=2 -DARDUINOJSON_ENABLE_ARDUINO_STRING=1
  -DARDUINOJSON_ENABLE_PROGMEM=0)

cc "${FLAGS[@]}" -c "${ROOT}/lib/TJpg_Decoder/tjpgd.c" -o "${WORK}/tjpgd.o"
c++ -std=c++17 "${FLAGS[@]}" -include LittleFS.h \
  "${HERE}/main.cpp" \
  "${ROOT}/src/screens/WeatherScreens.cpp" \
  "${ROOT}/src/screens/PhotoAlbumScreen.cpp" \
  "${ROOT}/src/screens/DrawUtils.cpp" \
  "${ROOT}/src/display/IconBitmap.cpp" \
  "${ROOT}/src/display/SmoothFont.cpp" \
  "${ROOT}/src/display/ClockFonts.cpp" \
  "${ROOT}/src/display/Jpeg.cpp" \
  "${ROOT}/src/time/TimeService.cpp" \
  "${ROOT}/src/weather/WeatherClient.cpp" \
  "${WORK}/tjpg/TJpg_Decoder.cpp" \
  "${GFX}/Arduino_GFX.cpp" "${GFX}/Arduino_G.cpp" \
  "${WORK}/tjpgd.o" -lz -o "${WORK}/render"

"${WORK}/render" "${ROOT}/data" "${WORK}/pictures" "${OUT}"
echo "Wrote ${OUT}"

if [[ $# -eq 0 ]]; then
  for used in "${DOCS}"/*.png; do
    cp "${OUT}/$(basename "${used}")" "${used}"
  done
  echo "Refreshed ${DOCS}"
fi
