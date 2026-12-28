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
            deps+=(cmake libarchive-tools dpkg-dev desktop-file-utils glslang-tools)
        fi
        sudo apt-get update -qq
        sudo apt-get install -y --no-install-recommends "${deps[@]}"
        export LLVM_PREFIX=/usr/lib/llvm-18
        export PATH="$LLVM_PREFIX/bin:$PATH"
        if [[ "$target" = Windows-x64 ]]; then
            # The SDK and MSYS2 libraries use the Universal CRT. Use the same
            # runtime for all newly compiled Windows modules.
            toolchain="$RUNNER_TEMP/llvm-mingw"
            mkdir -p "$toolchain"
            archive=llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64.tar.xz
            curl -fsSL --proto '=https' --proto-redir '=https' --retry 4 --max-time 480 \
                "https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/$archive" -o "$toolchain.tar.xz"
            echo "7f4e94c4c3a22644d55d161c15c3c0cb4aae2373a83af87e460bb8c0af7058be  $toolchain.tar.xz" | sha256sum -c -
            tar -xf "$toolchain.tar.xz" --strip-components=1 -C "$toolchain"
            export APERTURE_MINGW_CC="$toolchain/bin/x86_64-w64-mingw32-clang"
            "$APERTURE_MINGW_CC" --version
            ./build-windows.sh
        else
            ./build-linux.sh
        fi
        ;;
    *) exit 1 ;;
esac
test -s "dist/Aperture-$version-$target.zip"
if [[ "$target" = Windows-x64 ]]; then
    # Use Debian 13's wixl for native Windows packages on a hosted Linux build.
    docker run --rm -v "$PWD:/src:ro" -v "$PWD/dist:/src/dist" -w /src \
        -e DEBIAN_FRONTEND=noninteractive -e PYTHONDONTWRITEBYTECODE=1 debian:trixie-slim bash -ec '
        apt-get update -qq
        apt-get install -y --no-install-recommends python3 wixl msitools nsis gcc-mingw-w64-x86-64-win32
        python3 scripts/installers.py Windows-x64
        python3 scripts/installer_probe.py dist/Aperture-*-Windows-x64.zip dist/installer-checks
    '
else
    if [[ "$target" = Linux-x64 ]]; then desktop-file-validate linux/aperture.desktop; fi
    python3 scripts/installers.py "$target"
fi
