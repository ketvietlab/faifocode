#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Run inside Dockerfile.build on a native amd64 or arm64 host.
set -euo pipefail
source_dir=${1:-/src}
build_dir=${2:-/build/desktop}
output_dir=${3:-$build_dir/linux-packages}
if [ -n "$(git -C "$source_dir" status --porcelain)" ]; then
  echo 'Commit and sync the exact public source before building engineering artifacts.' >&2
  exit 1
fi
export SOURCE_DATE_EPOCH
SOURCE_DATE_EPOCH=$(git -C "$source_dir" show -s --format=%ct HEAD)
export QT_QPA_PLATFORM=offscreen LANG=C.UTF-8
python3 "$source_dir/tests/packaging/test_build_recipes.py"
node --test "$source_dir/apps/browser/test/runtime-smoke.test.mjs"
cmake -S "$source_dir" -B "$build_dir" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_LIBDIR=lib \
  -DCMAKE_PREFIX_PATH="${QT_ROOT:-/opt/qt/current}" \
  -DFAIFOCODE_EDITION=pro -DFAIFOCODE_BUILD_DESKTOP=ON -DFAIFOCODE_BUILD_TESTS=ON \
  -DFAIFOCODE_PRODUCTION_RELEASE=ON -DFAIFOCODE_ENABLE_REMOTE_DEMO=OFF \
  -DFAIFOCODE_LINUX_DESKTOP_PACKAGE=ON \
  -DFAIFOCODE_LINUX_PACKAGE_OUTPUT_DIR="$output_dir"
nice -n 10 cmake --build "$build_dir" --parallel 3 --target \
  faifocode_pro faifoengine faifoctl faifocode_bundled_browser_runtime_tests faifocode_daemon_claude_adapter_tests
ctest --test-dir "$build_dir" --output-on-failure --no-tests=error \
  -R '^faifocode_(bundled_browser_runtime|production_control|daemon_control_build_info|daemon_claude_adapter)_tests$'
python3 "$source_dir/tests/packaging/test_linux_desktop_packages.py"
nice -n 10 cmake --build "$build_dir" --parallel 3 --target faifocode_linux_packages
