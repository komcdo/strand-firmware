#!/bin/sh
# Builds Strand controller firmware: the stock firmware (pinned below) plus our effects engine, once
# for each board the stock firmware is released for (the [env:strand_*] in platformio_override.ini).
#   ./build.sh                               every board
#   ./build.sh strand_esp8266 strand_esp32   only these
# Output: firmware/out/strand-<release name, lowercased>.bin for each, the file a controller takes on
# its own update page, and out/manifest.json listing them. The Android app, when it sits next to this
# folder, gets the list and two of the images. A board whose build fails keeps its old image and the script ends with an error.
set -e
cd "$(dirname "$0")"
TAG=v16.0.1
# The release of this repository the images go in. Its number (2026.12.18.2 -> 2026121802) is built into
# each image, which reports it as strand.b, and goes in the app's list, so the app offers an update
# when the firmware changed without a new engine version.
RELEASE=2026.12.18.2
BUILD=$(echo "$RELEASE" | awk -F. '{ printf "%d%02d%02d%02d", $1, $2, $3, $4 }')
[ -d wled ] || git clone -q --depth 1 --branch "$TAG" https://github.com/wled/WLED.git wled
ln -sfn ../../usermods/strand_engine wled/usermods/strand_engine
cp platformio_override.ini wled/platformio_override.ini
docker build -q -t strand-fw docker >/dev/null
# -i: the commands come in on stdin
in_docker() {
  docker run --rm -i -e PLATFORMIO_BUILD_FLAGS="-D STRAND_FW_BUILD=$BUILD" -v "$PWD":/work -v strand-pio:/pio -v strand-npm:/work/wled/node_modules strand-fw "$@"
}

ALL=$(in_docker python3 ../manifest.py envs </dev/null)
ENVS=${*:-$ALL}
for e in $ENVS; do
  echo "$ALL" | grep -qx "$e" || { echo "build.sh: no such board: $e. One of:" >&2; echo "$ALL" >&2; exit 2; }
done

# One at a time, and past a board that fails: the others are still built and listed.
status=0
in_docker sh -s -- $ENVS <<'EOF' || status=$?
npm ci --silent || exit 1
failed=
for e in "$@"; do
  pio run -e "$e" && python3 ../manifest.py collect "$e" || failed="$failed $e"
done
python3 ../manifest.py manifest || exit 1
[ -z "$failed" ] || { echo "build.sh: FAILED:$failed" >&2; exit 1; }
EOF

# The app carries the two commonest boards and fetches the rest from the release of this repository
# named at the top, checking each file against the sizes and sums in its copy of the list.
BUNDLED="strand-esp8266.bin strand-esp32.bin"
APP=../android/app/src/main/assets/firmware
if [ -d ../android ]; then
  mkdir -p "$APP"
  rm -f "${APP:?}"/*.bin
  for f in $BUNDLED; do cp "out/$f" "$APP/"; done
  python3 - "$RELEASE" "$BUILD" > "$APP/manifest.json" <<'PY'
import json, sys
images = json.load(open("out/manifest.json"))
print(json.dumps({
    "version": sys.argv[1],
    "build": int(sys.argv[2]),
    "base": "https://github.com/komcdo/strand-firmware/releases/download/%s/" % sys.argv[1],
    "images": images,
}, indent=1))
PY
  # and the stock firmware for each board, for taking our effects off again
  python3 stock.py "$TAG" "$APP/manifest.json"
fi
ls -la out/
exit $status
