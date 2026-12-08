#!/bin/sh
# Export the approved FaifoCode brand rasters for both editions from the 1024 px mark
# (assets/brand/faifocode-mark.png) and Porto Faifo Sans Bold. Writes, per edition:
#   macOS .icns (16–512 @1x/@2x), a PNG-backed Windows .ico, the 1024 px window icon PNG and
#   the Linux hicolor set (16–512): core/assets/linux/hicolor (Lite), packaging/linux/hicolor
#   (Pro). Jay's decision: both editions share one icon; "Pro" appears only in the lockup.
# Pro also gets the DMG lockup (packaging/macos/dmg-lockup.png) and the MSIX logos
# (packaging/windows/msix/Assets).
# macOS tools: swiftc (AppKit/CoreText), sips, iconutil; Python 3 writes the ICOs.
# WORDMARK_FONT=/path/PortoFaifoSans-Bold.ttf skips the download of the pinned Porto Faifo release.
# Terminal keeps its own icon: core/assets/icons/generate-terminal-icon.sh.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mark="$root/assets/brand/faifocode-mark.png"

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

# The mark derivatives the apps embed, so neither scales 1024 px down at runtime: QML (sidebar
# lockup, empty state) loads 128 px; the widget lockup loads 256 px (core's copy serves Lite).
for size in 128 256; do
    sips -z "$size" "$size" "$mark" --out "$root/assets/brand/faifocode-mark-$size.png" >/dev/null
done
cp "$root/assets/brand/faifocode-mark-256.png" "$root/core/assets/brand/faifocode-mark-256.png"

export_edition() {
    edition="$1"   # lite | pro
    brand_dir="$2" # where faifocode-app-icon.png goes
    icon_dir="$3"  # where FaifoCode.icns / FaifoCode.ico go
    icon_name="$4" # Linux icon name (the .desktop Icon= value)
    hicolor="$5"   # Linux hicolor theme directory
    out="$work/$edition"
    mkdir -p "$out"
    for size in 16 32 48 64 128 256 512 1024; do
        render icon "$edition" "$mark" "$WORDMARK_FONT" "$size" "$out/$size.png"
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

# core/ builds without the Pro directories, so Lite's Linux files live inside it.
export_edition lite "$root/core/assets/brand" "$root/core/assets/icons" faifocode \
    "$root/core/assets/linux/hicolor"
export_edition pro "$root/assets/brand" "$root/assets/icons" faifocode-pro \
    "$root/packaging/linux/hicolor"
# MSIX logos for the Microsoft Store package (packaging/windows/msix): scale-100 sizes, without
# resource qualifiers, since the package has no resources.pri.
for logo in StoreLogo:50 Square44x44Logo:44 Square150x150Logo:150; do
    render icon pro "$mark" "$WORDMARK_FONT" "${logo#*:}" \
        "$root/packaging/windows/msix/Assets/${logo%%:*}.png"
done
# README lockups, @2x of a 48 px wordmark, one per GitHub colour scheme.
for theme in light dark; do
    render lockup lite "$mark" "$WORDMARK_FONT" 96 "$theme" \
        "$root/core/assets/brand/faifocode-lockup-$theme.png"
    render lockup pro "$mark" "$WORDMARK_FONT" 96 "$theme" \
        "$root/assets/brand/faifocode-pro-lockup-$theme.png"
done
# The DMG installs Pro; its background is dark, so the lockup uses the dark-theme colours.
# 2× the sidebar's 17 px wordmark, drawn at half size on the 660 × 420 pt background.
render lockup pro "$mark" "$WORDMARK_FONT" 34 dark "$root/packaging/macos/dmg-lockup.png"
