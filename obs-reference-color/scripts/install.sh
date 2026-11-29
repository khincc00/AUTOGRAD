#!/bin/bash
# Copies the built plugin bundle into OBS Studio's user plugin folder.
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
BUNDLE="$HERE/build/obs-reference-color.plugin"
DEST="$HOME/Library/Application Support/obs-studio/plugins"

if [ ! -d "$BUNDLE" ]; then
    echo "Bundle not found. Build first: scripts/build.sh" >&2
    exit 1
fi

mkdir -p "$DEST"
rm -rf "$DEST/obs-reference-color.plugin"
cp -R "$BUNDLE" "$DEST/"
echo "Installed to: $DEST/obs-reference-color.plugin"
echo "Restart OBS Studio, then add the filter: Source > Filters > + > Reference Color Match"
