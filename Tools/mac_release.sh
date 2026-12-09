#!/bin/bash
# Builds the macOS (Apple silicon) release zip on this Mac, the way the CI's "MacOS Build (ARM64)" and the
# alpha workflow's bundle step do, for when the CI's Mac build fails.
# Usage: Tools/mac_release.sh TAG [--upload]
# Builds from a clean export of TAG (not the working tree, whose Data holds logs and saves), into
# CortexCommand.macos-arm64.zip in the current directory. --upload adds it to TAG's GitHub release.
set -euo pipefail
tag=${1:?usage: $0 TAG [--upload]}
repo=nuuner/Cortex-Command-Community-Project
label="macOS (Apple silicon)"
out="$PWD/CortexCommand.macos-arm64.zip"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/src"
git -C "$(dirname "$0")/.." archive "$tag" | tar -x -C "$work/src"
cd "$work/src"

# Same compiler and target as the CI: Apple clang builds crash inside FMOD on shutdown.
gcc_major=$(brew list --versions gcc | awk '{print $2}' | cut -d. -f1)
export CC=gcc-$gcc_major CXX=g++-$gcc_major MACOSX_DEPLOYMENT_TARGET=11.1
# Homebrew's gcc doesn't find the system libraries without it ("library 'System' not found").
export SDKROOT=$(xcrun --show-sdk-path)

meson setup --buildtype=release -Ddebug_type=release -Db_lto=false build
meson configure -Dinstall_data=false -Dinstall_runner=false -Dfmod_dir=Contents/Frameworks \
  --bindir=Contents/MacOS --prefix=/ -Ddylibbundler_args="-s $(brew --prefix)/lib" build
meson compile -C build
meson install --skip-subprojects --destdir="$work/Cortex Command.app" -C build
# Apple Silicon refuses to run arm64 code with an invalid signature.
codesign --force --deep --sign - "$work/Cortex Command.app"
codesign --verify --deep --strict --verbose=2 "$work/Cortex Command.app"
(cd "$work" && tar -cf CortexCommand-arm64.tar "Cortex Command.app")

rm -f "$out"
zip -j "$out" "$work/CortexCommand-arm64.tar" external/lib/macos/libfmod.dylib
zip -q -r -u "$out" Data
echo "Built $out"

if [ "${2:-}" = --upload ]; then
  gh release upload "$tag" "$out#$label" -R "$repo"
  echo "Uploaded to $tag"
fi
