#!/bin/sh
# CFITSIO's expression parser embeds __FILE__. Use a build-root-independent prefix.
set -eu
prefix="$1"
shift
cache="${APERTURE_CACHE:-$PWD/.cache}"
mkdir -p "$cache" "$prefix"
archive="$cache/cfitsio-4.7.0.tar.gz"
if [ ! -f "$archive" ]; then
    curl --fail --silent --show-error --location --retry 3 --proto '=https' \
        https://codeload.github.com/HEASARC/cfitsio/tar.gz/refs/tags/cfitsio-4.7.0 -o "$archive"
fi
printf '%s  %s\n' f281ca292407d8682e83a37ea68fce6e1383d2449d923647ea62fa0570c59aee "$archive" | shasum -a 256 -c -
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/src"
tar -xzf "$archive" --strip-components=1 -C "$work/src"
cmake -S "$work/src" -B "$work/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
    -DCMAKE_C_FLAGS="-ffile-prefix-map=$work/src=cfitsio" -DBUILD_SHARED_LIBS=ON -DUSE_CURL=OFF -DUSE_BZIP2=OFF \
    -DTESTS=OFF -DUTILS=OFF -DUSE_PTHREADS=ON "$@"
cmake --build "$work/build" --parallel "${APERTURE_BUILD_JOBS:-4}"
cmake --install "$work/build"
cp "$work/src/licenses/License.txt" "$prefix/License.txt"
