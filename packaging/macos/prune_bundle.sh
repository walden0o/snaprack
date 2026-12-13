#!/bin/bash

# Slim a macdeployqt-ed SnapRack.app bundle:
#  1. remove frameworks/plugins the pure QtWidgets app never uses
#     (macdeployqt over-deploys them transitively)
#  2. thin universal Qt binaries to the target architecture with lipo
#
# Usage: prune_bundle.sh <app_path> [target_arch]
# target_arch defaults to the host architecture; thinning is skipped for
# anything else (e.g. a universal build).

APP_PATH="$1"
TARGET_ARCH="$2"

if [ -z "$APP_PATH" ]; then
    echo "Usage: prune_bundle.sh <app_path> [target_arch]"
    exit 1
fi

if [ -z "$TARGET_ARCH" ]; then
    TARGET_ARCH=$(uname -m)
fi

FRAMEWORKS="$APP_PATH/Contents/Frameworks"
PLUGINS="$APP_PATH/Contents/PlugIns"

echo "Pruning bundle: $APP_PATH (arch: $TARGET_ARCH)"

# SnapRack is a pure QtWidgets app: no QML/QtQuick, no DBus on macOS,
# no virtual keyboard. macdeployqt still deploys these transitively.
# NOTE: QtDBus must stay even though the app never uses DBus on macOS —
# the official Qt build links it from QtGui itself, and deleting it makes
# the bundle fail dyld at launch (app clicks dead, no window).
for fw in QtQuick QtQuickWidgets QtQml QtQmlModels QtQmlWorkerScript \
          QtVirtualKeyboard QtPdf QtPdfWidgets QtWebEngineCore QtWebEngineWidgets; do
    if [ -d "$FRAMEWORKS/$fw.framework" ]; then
        echo "  removing $fw.framework"
        rm -rf "$FRAMEWORKS/$fw.framework"
    fi
done

# Plugins that pull in the frameworks above or serve unused features
rm -rf "$PLUGINS/platforminputcontexts" 2>/dev/null
rm -f "$PLUGINS/imageformats/libqpdf.dylib" 2>/dev/null

# Thin multi-architecture binaries down to the target arch. Official Qt
# builds ship universal (x86_64+arm64) libraries; each package only needs
# one slice.
thin_file() {
    local f="$1"
    local info
    info=$(lipo "$f" -info 2>/dev/null) || return 0
    case "$info" in
        *"are:"*"${TARGET_ARCH}"*)
            if mv "$f" "$f.snaprack-fat" &&
               lipo "$f.snaprack-fat" -thin "$TARGET_ARCH" -output "$f" 2>/dev/null; then
                rm -f "$f.snaprack-fat"
                echo "  thinned: $f"
            else
                # restore on any failure — a fat copy beats a missing one
                [ -f "$f.snaprack-fat" ] && mv "$f.snaprack-fat" "$f"
            fi
            ;;
    esac
}

case "$TARGET_ARCH" in
    arm64 | x86_64)
        while IFS= read -r -d '' f; do
            thin_file "$f"
        done < <(find "$APP_PATH/Contents" -type f \
                 \( -name "*.dylib" -o -name "Qt*" \) -print0 2>/dev/null)
        ;;
    *)
        echo "  skipping lipo thinning (arch '$TARGET_ARCH' is not a single slice)"
        ;;
esac

echo "Pruning complete"
