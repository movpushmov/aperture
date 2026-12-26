#!/bin/bash
# Run on GitHub's Apple Silicon image. Each matrix job produces one new archive.
set -euo pipefail
target="${1:?Missing target}"
test "$(uname -m)" = arm64
version=$(python3 scripts/version.py)
test "$version" = "$RELEASE_VERSION"
sw_vers
# Prefer the same SDK as the pinned macOS compiler on the Xcode 27 image.
if [[ -d /Applications/Xcode_27.2.app/Contents/Developer ]]; then
    export DEVELOPER_DIR=/Applications/Xcode_27.2.app/Contents/Developer
fi
xcodebuild -version
export HOMEBREW_NO_AUTO_UPDATE=1 HOMEBREW_NO_INSTALL_CLEANUP=1
deps=(go llvm lld)
case "$target" in
    macOS-arm64) deps+=(cmake zstd lz4 libgit2) ;;
    Windows-x64) deps+=(mingw-w64 cairo little-cms2 libidn2 libgit2 glslang) ;;
    Linux-x64) deps+=(little-cms2) ;;
    *) exit 1 ;;
esac
brew install "${deps[@]}"
go version
case "$target" in
    macOS-arm64)
        export MACOSX_DEPLOYMENT_TARGET=27.2
        ./build-macos.sh
        python3 scripts/package.py dist/Aperture.app Aperture.app "dist/Aperture-$version-$target.zip"
        ;;
    Windows-x64) ./build-windows.sh ;;
    Linux-x64) ./build-linux.sh ;;
esac
test -s "dist/Aperture-$version-$target.zip"
