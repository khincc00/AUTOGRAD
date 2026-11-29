#!/bin/bash
# Builds a distributable DMG: the universal plugin, a double-click installer, and a short guide.
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
NAME="Reference Color Match"
DIST="$HERE/dist"
STAGE="$DIST/stage"
DMG="$DIST/ReferenceColorMatch-mac.dmg"

"$HERE/scripts/build.sh"

rm -rf "$STAGE" "$DMG"
mkdir -p "$STAGE"
cp -R "$HERE/build/obs-reference-color.plugin" "$STAGE/"

cat > "$STAGE/Install.command" <<'INSTALL'
#!/bin/bash
# Installs Reference Color Match into OBS Studio's user plugin folder.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
DEST="$HOME/Library/Application Support/obs-studio/plugins"

mkdir -p "$DEST"
rm -rf "$DEST/obs-reference-color.plugin"
cp -R "$HERE/obs-reference-color.plugin" "$DEST/"
# Files downloaded from the internet carry a quarantine flag that can block loading.
xattr -dr com.apple.quarantine "$DEST/obs-reference-color.plugin" 2>/dev/null || true

echo "Installed to: $DEST/obs-reference-color.plugin"
echo "Restart OBS Studio, then add the filter: Source > Filters > + > Reference Color Match"
read -r -p "Press Return to close..." _
INSTALL
chmod +x "$STAGE/Install.command"

cat > "$STAGE/BACA-DULU.txt" <<'GUIDE'
Reference Color Match - filter untuk OBS Studio (macOS)

Cara pasang:
1. Tutup OBS Studio jika sedang terbuka.
2. Double-click "Install.command".
   Jika macOS menolak karena aplikasi dari pengembang tidak dikenal:
   klik kanan Install.command > Open > Open.
3. Buka OBS Studio, pilih sumber, lalu Source > Filters > + > Reference Color Match.
4. Pilih gambar referensi di "Reference image".

Untuk menghapus: hapus folder
~/Library/Application Support/obs-studio/plugins/obs-reference-color.plugin
lalu restart OBS.

Versi OBS yang diuji: 33.0.1. Plugin ini universal (Apple Silicon dan Intel).
GUIDE

rm -rf "$DIST/dmg-src" && mkdir -p "$DIST/dmg-src" && cp -R "$STAGE/." "$DIST/dmg-src/"
hdiutil create -quiet -volname "$NAME" -srcfolder "$DIST/dmg-src" -ov -format UDZO "$DMG"
rm -rf "$DIST/dmg-src"
echo "Created: $DMG"
