#!/usr/bin/env bash
# Build a .deb for the no-Qt snaprack-lite binary (no Qt dependencies).
# Usage: ./package.sh [path-to-release-binary]
set -euo pipefail
cd "$(dirname "$0")"

BIN="${1:-target/release/snaprack-lite}"
if [ ! -x "$BIN" ]; then
  echo "missing release binary: $BIN (cargo build --release first)" >&2
  exit 1
fi
VERSION=$(sed -n 's/^version = "\(.*\)"/\1/p' Cargo.toml | head -1)
OUTDIR="$PWD/dist"
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT

install -Dm755 "$BIN" "$STAGE/usr/bin/snaprack-lite"
install -Dm644 tools/snaprack-lite.desktop "$STAGE/usr/share/applications/snaprack-lite.desktop"
ICON="$PWD/../data/img/hicolor/128x128/apps/org.snaprack.SnapRack.png"
[ -f "$ICON" ] && install -Dm644 "$ICON" "$STAGE/usr/share/icons/hicolor/128x128/apps/snaprack-lite.png"
install -Dm644 README.md "$STAGE/usr/share/doc/snaprack-lite/README.md"

SIZE=$(du -sk "$STAGE" | cut -f1)
mkdir -p "$STAGE/DEBIAN"
cat > "$STAGE/DEBIAN/control" <<CONTROL
Package: snaprack-lite
Version: $VERSION
Section: graphics
Priority: optional
Architecture: amd64
Installed-Size: $SIZE
Depends: libc6
Maintainer: SnapRack contributors <noreply@example.invalid>
Description: SnapRack Lite - no-Qt lightweight screenshot tool
 Lightweight rewrite of SnapRack: screen capture, annotation overlay,
 clipboard history, top-edge rack, tray icon and settings window.
CONTROL
chmod 0644 "$STAGE/DEBIAN/control"

mkdir -p "$OUTDIR"
OUT="$OUTDIR/snaprack-lite_${VERSION}_amd64.deb"
dpkg-deb --build --root-owner-group "$STAGE" "$OUT" >/dev/null
echo "$OUT"
