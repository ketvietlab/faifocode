#!/bin/sh
# Export the desktop branding from the FaifoText and FaifoCode marks and Porto Faifo Sans Bold.
# Usage: generate-app-icons.sh [lite|pro|all]. Writes the selected edition's app icons,
# runtime brand assets and README lockups, plus the DMG and MSIX artwork for Pro.
# macOS tools: swiftc (AppKit/CoreText), sips, iconutil; Python 3 writes the ICOs.
# WORDMARK_FONT=/path/PortoFaifoSans-Bold.ttf skips the download of the pinned Porto Faifo release.
# Terminal keeps its own icon: core/assets/icons/generate-terminal-icon.sh.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
selection=${1:-all}
case "$selection" in
    lite|pro|all) ;;
    *) echo "Usage: $0 [lite|pro|all]" >&2; exit 2 ;;
esac
lite_mark="$root/core/assets/brand/faifotext-mark.png"
pro_mark="$root/assets/brand/faifocode-mark.png"

if [ -z "${WORDMARK_FONT:-}" ]; then
    # The Porto Faifo 1.1.1 Sans archive the approved lockup rasters are drawn with.
    curl -fsSL -o "$work/pf-sans.zip" \
        https://github.com/ketvietlab/porto-faifo/releases/download/v1.1.1/PFSans-1.1.1.zip
    echo "aae6d9f4f40bede041790cb259427230656ba4dd95177d67e33995c6cd492f0c  $work/pf-sans.zip" |
        shasum -a 256 -c - >/dev/null
    unzip -q "$work/pf-sans.zip" -d "$work/pf-sans"
    WORDMARK_FONT=$(find "$work/pf-sans" -name PortoFaifoSans-Bold.ttf | head -n 1)
fi
swiftc -O -o "$work/render" "$root/assets/icons/render-brand.swift"
render() { "$work/render" "$@"; }

export_edition() {
    edition="$1"   # lite | pro
    brand_dir="$2" # where faifocode-app-icon.png goes
    icon_dir="$3"  # where FaifoCode.icns / FaifoCode.ico go
    icon_name="$4" # Linux icon name (the .desktop Icon= value)
    hicolor="$5"   # Linux hicolor theme directory
    source_mark="$6"
    out="$work/$edition"
    mkdir -p "$out"
    for size in 16 32 48 64 128 256 512 1024; do
        render icon "$edition" "$source_mark" "$WORDMARK_FONT" "$size" "$out/$size.png"
    done
    cp "$out/1024.png" "$brand_dir/faifocode-app-icon.png"
    iconset="$out/FaifoCode.iconset"
    mkdir "$iconset"
    for size in 16 32 128 256 512; do
        cp "$out/$size.png" "$iconset/icon_${size}x${size}.png"
        cp "$out/$((size * 2)).png" "$iconset/icon_${size}x${size}@2x.png"
    done
    iconutil -c icns "$iconset" -o "$icon_dir/FaifoCode.icns"
    python3 -I - "$out" "$icon_dir/FaifoCode.ico" <<'PYICO'
import pathlib, struct, sys
work, output = map(pathlib.Path, sys.argv[1:])
sizes = (16, 32, 48, 64, 128, 256)
images = [(size, (work / f"{size}.png").read_bytes()) for size in sizes]
header = struct.pack("<HHH", 0, 1, len(images))
offset = len(header) + 16 * len(images)
entries = []
for size, data in images:
    entries.append(struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset))
    offset += len(data)
output.write_bytes(header + b"".join(entries) + b"".join(data for _, data in images))
PYICO
    rm -rf "$hicolor"
    for size in 16 32 48 64 128 256 512; do
        mkdir -p "$hicolor/${size}x${size}/apps"
        cp "$out/$size.png" "$hicolor/${size}x${size}/apps/$icon_name.png"
    done
}

if [ "$selection" != pro ]; then
    # core/ builds independently, so all FaifoText runtime branding lives inside it.
    export_edition lite "$root/core/assets/brand" "$root/core/assets/icons" faifocode \
        "$root/core/assets/linux/hicolor" "$lite_mark"
    render mark lite "$lite_mark" "$WORDMARK_FONT" 256 "$root/core/assets/brand/faifotext-mark-256.png"
    for theme in light dark; do
        render lockup lite "$lite_mark" "$WORDMARK_FONT" 96 "$theme" \
            "$root/core/assets/brand/faifocode-lockup-$theme.png"
    done
fi

if [ "$selection" != lite ]; then
    for size in 128 256; do
        sips -z "$size" "$size" "$pro_mark" --out "$root/assets/brand/faifocode-mark-$size.png" >/dev/null
    done
    # Keep the Pro specimen available to the standalone editor's About tests.
    cp "$root/assets/brand/faifocode-mark-256.png" "$root/core/assets/brand/faifocode-mark-256.png"
    export_edition pro "$root/assets/brand" "$root/assets/icons" faifocode-pro \
        "$root/packaging/linux/hicolor" "$pro_mark"

    # MSIX logos: one file per Windows scale, and the exact sizes the taskbar, Start list and
    # Alt+Tab ask for. makepri indexes the qualifiers in the names into resources.pri.
    msix="$root/packaging/windows/msix/Assets"
    rm -f "$msix"/*.png
    msix_logo() { render icon pro "$pro_mark" "$WORDMARK_FONT" "$1" "$msix/$2.png"; }
    for scale in 100 125 150 200 400; do
        msix_logo $(((50 * scale + 50) / 100)) "StoreLogo.scale-$scale"
        msix_logo $(((44 * scale + 50) / 100)) "Square44x44Logo.scale-$scale"
        msix_logo $(((150 * scale + 50) / 100)) "Square150x150Logo.scale-$scale"
    done
    for size in 16 24 32 48 256; do
        target="Square44x44Logo.targetsize-$size"
        msix_logo "$size" "$target"
        # The icon carries its own tile, so the unplated forms are the same picture: without
        # them Windows puts an accent-coloured plate behind it.
        cp "$msix/$target.png" "$msix/${target}_altform-unplated.png"
        cp "$msix/$target.png" "$msix/${target}_altform-lightunplated.png"
    done
    for theme in light dark; do
        render lockup pro "$pro_mark" "$WORDMARK_FONT" 96 "$theme" \
            "$root/assets/brand/faifocode-pro-lockup-$theme.png"
    done
    # Render the 17 px DMG wordmark at 2×.
    render lockup pro "$pro_mark" "$WORDMARK_FONT" 34 dark "$root/packaging/macos/dmg-lockup.png"
fi
