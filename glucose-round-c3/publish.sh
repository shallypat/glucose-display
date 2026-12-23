#!/bin/bash
# Build the firmware and write the two files to upload to GitHub Pages.
#
# Usage (from the folder with your YAML and libre_setup.h):
#   bash publish.sh glucose-round-c3.yaml ~/glucose-display/esp32c3-round
#
# The second argument is the folder for THIS hardware model inside your local copy
# of the GitHub Pages repo. It must match the folder in the YAML's update_url.
set -euo pipefail

YAML="${1:?Usage: ./publish.sh <device.yaml> <output folder>}"
OUT="${2:?Usage: ./publish.sh <device.yaml> <output folder>}"

# Read a value from the YAML's substitutions, e.g.  fw_version: "1.0.3"
sub() {
  grep -E "^[[:space:]]+$1:" "$YAML" | head -1 | sed -E "s/^[^:]+:[[:space:]]*//; s/^\"//; s/\"[[:space:]]*(#.*)?$//"
}

NAME="$(sub name)"
VERSION="$(sub fw_version)"
CHIP="$(sub chip_family)"
URL="$(sub update_url)"
FOLDER="$(basename "$OUT")"

if [ -z "$NAME" ] || [ -z "$VERSION" ] || [ -z "$CHIP" ] || [ -z "$URL" ]; then
  echo "Couldn't read name / fw_version / chip_family / update_url from $YAML" >&2
  exit 1
fi
case "$URL" in
  */"$FOLDER"/manifest.json) ;;
  *) echo "Output folder '$FOLDER' doesn't match update_url in $YAML:" >&2
     echo "  $URL" >&2
     exit 1 ;;
esac
if [ -f "$OUT/manifest.json" ] && grep -q "\"version\": \"$VERSION\"" "$OUT/manifest.json"; then
  echo "manifest.json already has version $VERSION - bump fw_version in $YAML first." >&2
  exit 1
fi

echo "Building $NAME version $VERSION for $CHIP..."
esphome compile "$YAML"

BIN="$(dirname "$YAML")/.esphome/build/$NAME/build/firmware.ota.bin"
if [ ! -f "$BIN" ]; then
  echo "Can't find $BIN" >&2
  exit 1
fi

mkdir -p "$OUT"
cp "$BIN" "$OUT/firmware.ota.bin"
MD5="$(md5 -q "$OUT/firmware.ota.bin" 2>/dev/null || md5sum "$OUT/firmware.ota.bin" | cut -d' ' -f1)"

cat > "$OUT/manifest.json" <<EOF
{
  "name": "Glucose Display",
  "version": "$VERSION",
  "builds": [
    {
      "chipFamily": "$CHIP",
      "ota": {
        "path": "firmware.ota.bin",
        "md5": "$MD5",
        "summary": "Glucose Display $VERSION"
      }
    }
  ]
}
EOF

echo
echo "Done. Wrote:"
echo "  $OUT/firmware.ota.bin"
echo "  $OUT/manifest.json  (version $VERSION, md5 $MD5)"
echo
echo "Now commit and push the repo. Devices check every 6 hours."
