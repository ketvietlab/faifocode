#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Puts the pinned osv-scanner on the PATH of a GitHub Actions job (Linux x86_64).
# Change the version and the SHA-256 together, using the checksum file of that release.
set -euo pipefail
version=2.8.1
sha256=57f5f728d1d2e5fe74c38e9e900d3ce707316b206360cfc3a798eb997d183b1f

folder="$RUNNER_TEMP/osv-scanner"
mkdir -p "$folder"
curl --fail --silent --show-error --location --proto '=https' --retry 3 \
  --output "$folder/osv-scanner" \
  "https://github.com/google/osv-scanner/releases/download/v$version/osv-scanner_linux_amd64"
echo "$sha256  $folder/osv-scanner" | sha256sum --check --strict
chmod +x "$folder/osv-scanner"
echo "$folder" >> "$GITHUB_PATH"
