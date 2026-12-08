#!/usr/bin/env bash
# Builds the computer-use fixture app (dev.faifocode.computer.fixture) and, next to it,
# fixture-cover: a bundle-less occluder for the background checks in e2e.mjs.
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
out="${1:-$here/dist}"
app="$out/FaifoComputer Fixture.app"
rm -rf "$app"
mkdir -p "$app/Contents/MacOS"
swiftc -O "$here/scripts/fixture-target.swift" -o "$app/Contents/MacOS/FaifoComputerFixture"
/usr/libexec/PlistBuddy -c "Add :CFBundleIdentifier string dev.faifocode.computer.fixture" \
    -c "Add :CFBundleName string FaifoComputer Fixture" \
    -c "Add :CFBundleExecutable string FaifoComputerFixture" \
    -c "Add :CFBundlePackageType string APPL" "$app/Contents/Info.plist" >/dev/null
codesign --force --sign - "$app"
swiftc -O "$here/scripts/fixture-cover.swift" -o "$out/fixture-cover"
echo "$app"
