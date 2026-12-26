#!/bin/bash
# One GitHub-hosted machine per package. The checkout is already versioned.
set -euo pipefail
target="${1:?Missing target}"
version=$(python3 scripts/version.py)
test "$version" = "$RELEASE_VERSION"
case "$target" in
    macOS-arm64)
        test "$(uname -m)" = arm64
        sw_vers
        xcodebuild -version
        export HOMEBREW_NO_AUTO_UPDATE=1 HOMEBREW_NO_INSTALL_CLEANUP=1
        brew install go llvm lld cmake zstd lz4 libgit2
        export MACOSX_DEPLOYMENT_TARGET=27.2
        ./build-macos.sh
        python3 scripts/package.py dist/Aperture.app Aperture.app "dist/Aperture-$version-$target.zip"
        ;;
    Linux-x64|Windows-x64)
        deps=(clang-18 llvm-18 lld-18 liblcms2-dev rsync)
        if [[ "$target" = Windows-x64 ]]; then
            deps+=(gcc-mingw-w64-x86-64-win32 binutils-mingw-w64-x86-64 libcairo2-dev glslang-tools xxd zstd)
        else
            deps+=(libarchive-tools)
        fi
        sudo apt-get update -qq
        sudo apt-get install -y --no-install-recommends "${deps[@]}"
        export LLVM_PREFIX=/usr/lib/llvm-18
        export PATH="$LLVM_PREFIX/bin:$PATH"
        if [[ "$target" = Windows-x64 ]]; then ./build-windows.sh; else ./build-linux.sh; fi
        ;;
    *) exit 1 ;;
esac
test -s "dist/Aperture-$version-$target.zip"
