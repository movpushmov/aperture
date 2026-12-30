#!/bin/bash
# Build for x86_64 Linux on an Apple Silicon or Linux host.
set -euo pipefail
cd "$(dirname "$0")"
project="$PWD"
. scripts/cross-sdk.sh
target=x86_64-unknown-linux-gnu
version=$(python3 scripts/version.py)
work=$(mktemp -d "${TMPDIR:-/tmp}/aperture-linux.XXXXXX")
trap 'rm -rf "$work"' EXIT
out="$work/out"
if [ "$(uname -s)" = Linux ]; then
    export LLVM_PREFIX="${LLVM_PREFIX:-/usr}"
    cms=/usr
else
    export LLVM_PREFIX="$(brew --prefix llvm)"
    export PATH="$(brew --prefix lld)/bin:$PATH"
    cms="$(brew --prefix little-cms2)"
fi
export APERTURE_SYSROOT="$work/sysroot"
export TEYRA_CLANG="$project/linux/cross-clang"
unset APERTURE_GUI TEYRA_UI_LIBRARY
mkdir -p "$out"/Resources/{Runtime,Licenses,NodeSDK/bin,Profiles,Examples} "$work/tool" "$work/source"
python3 linux/fetch.py "$APERTURE_SYSROOT"
ln -s usr/lib "$APERTURE_SYSROOT/lib"
ln -s usr/lib64 "$APERTURE_SYSROOT/lib64"

runtime="$out/Resources/Runtime"
sdk="$out/Resources/NodeSDK/bin"
wasm="$APERTURE_SYSROOT/wasmtime"
cc="$TEYRA_CLANG"

# Match the tiled FITS reader's minimum version on every platform.
# Use target zlib and never link the build host's curl or compression libraries.
scripts/cfitsio.sh "$work/cfitsio" \
    -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
    -DCMAKE_SYSROOT="$APERTURE_SYSROOT" -DCMAKE_C_COMPILER="$cc" -DCMAKE_CXX_COMPILER="$cc" \
    -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
    -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY \
    -DZLIB_INCLUDE_DIR="$APERTURE_SYSROOT/usr/include" \
    -DZLIB_LIBRARY="$APERTURE_SYSROOT/usr/lib/x86_64-linux-gnu/libz.so.1"
cp -L "$work/cfitsio/lib/libcfitsio.so.10" "$runtime/"
cp "$work/cfitsio/License.txt" "$out/Resources/Licenses/CFITSIO.txt"

glslangValidator -D -V -S comp -e main --vn blur_spirv -o "$work/blur-spirv.h" src/native/pixels.hlsl
"$cc" -O3 -shared -fPIC -ffp-contract=off -I"$work" linux/compute.c src/native/gpu-sdl.c \
    -o "$runtime/libaperture_compute.so" -lSDL3 -lm -pthread
"$cc" -O2 -shared -fPIC linux/desktop.c -o "$runtime/libaperture_desktop.so" -lSDL3 -ldl
"$cc" -O2 -shared -fPIC linux/drag-x11.c -o "$runtime/libaperture_drag_x11.so" -lSDL3 -lX11
"$cc" -O2 -shared -fPIC linux/drag-wayland.c -o "$runtime/libaperture_drag_wayland.so" -lSDL3 -lwayland-client -pthread
"$cc" -O3 -shared -fPIC -ffp-contract=off src/native/posix-fits.c -o "$runtime/libaperture_fits.so" \
    -Wl,-rpath,'$ORIGIN/../NodeSDK/lib' -l:libmbedcrypto.so.16
"$cc" -O2 -shared -fPIC windows/export.c -o "$runtime/libaperture_export.so" -lpng16 -ljpeg -lz
"$cc" -O2 -shared -fPIC windows/wasm.c -I"$wasm/include" -L"$wasm/lib" -lwasmtime -o "$runtime/libaperture_wasm.so"
"$cc" -O2 macos/git-reader.c -o "$sdk/git-reader" -lgit2
clang windows/profiles.c -I"$cms/include" -L"$cms/lib" -llcms2 -o "$work/profiles"
(cd "$out/Resources/Profiles" && "$work/profiles")
scripts/build-updater.sh Linux-x64 "$out/aperture-update"
scripts/build-mcp.sh Linux-x64 "$out/Resources/aperture-mcp"
cp LICENSE "$out/"
cp examples/*/*.yasip-plugin examples/*/*.aplugin "$out/Resources/Examples/"
cp src/aperture/assets/LICENSE-M42.txt "$out/Resources/"
python3 scripts/version.py > "$out/Resources/Aperture.version"

if [ -n "${APERTURE_SDK_APP:-}" ]; then
    python3 "$project/scripts/reuse-sdk.py" Linux-x64 "$work/out"
else
    rsync -a --exclude .teyra --exclude .git --exclude .DS_Store "$teyra"/{compiler,extensions,runtime,third_party,std,native,tools} "$work/tool/"
    mkdir -p "$work/out/Resources/Licenses"
    cp "$teyra/LICENSE" "$work/out/Resources/Licenses/Teyra.txt"
fi
rsync -a --exclude .teyra --exclude .git --exclude .DS_Store src "$work/source/"
cp project.json "$work/source/"
if [ -z "${APERTURE_SDK_APP:-}" ]; then
    python3 linux/prepare_ui.py "$work/tool/native/ui/desktop"
    cd "$work/tool"
    "$compiler" build native/ui/desktop/aperture.te --target "$target" --prod -o "$out/libteyra_ui_native.so" --lib
    mv "$out/libteyra_ui_native.h" "$work/"
fi
cd "$work/source"
"$compiler" build src/main.te --target "$target" --prod -o "$out/Aperture"
"$compiler" build src/cli.te --target "$target" --prod -o "$out/aperture-cli"
if [ -z "${APERTURE_SDK_APP:-}" ]; then
    cd "$work/tool"
    (unset TEYRA_CLANG; "$compiler" run tools/generate_std_bundle.te -- --project "$work/tool")
    "$compiler" build compiler/main.te --target "$target" --prod -o "$sdk/teyra"
    python3 "$project/scripts/stage-std.py" "$work/tool/std" "$sdk/std"
fi
cd "$project"
python3 linux/package.py "$APERTURE_SYSROOT" "$out"
python3 scripts/package.py "$out" Aperture "dist/Aperture-$version-Linux-x64.zip"
