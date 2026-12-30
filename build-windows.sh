#!/bin/bash
# Cross-build x86_64 Windows, with a matched Teyra compiler, UI service and node SDK.
set -euo pipefail
cd "$(dirname "$0")"
project="$PWD"
. scripts/cross-sdk.sh
target=x86_64-w64-windows-gnu
version=$(python3 scripts/version.py)
mkdir -p dist
# Keep the SDK compiler and DLL entry outside the application's profile.
work=$(mktemp -d "${TMPDIR:-/tmp}/aperture-windows.XXXXXX")
trap 'rm -rf "$work"' EXIT
if [ "$(uname -s)" = Linux ]; then
    export LLVM_PREFIX="${LLVM_PREFIX:-/usr}"
    cms=/usr
    export MINGW_SYSROOT=/usr/x86_64-w64-mingw32
    cairo=/usr
else
    export LLVM_PREFIX="$(brew --prefix llvm)"
    export MINGW_SYSROOT="$(brew --prefix mingw-w64)/toolchain-x86_64"
    export PATH="$(brew --prefix lld)/bin:$PATH"
    cairo="$(brew --prefix cairo)"
    cms="$(brew --prefix little-cms2)"
fi
export TEYRA_CLANG="$work/cross-clang"
unset TEYRA_UI_LIBRARY APERTURE_GUI
scripts="$project/windows"
cd "$work"
mkdir -p assets tool source out/Resources/{Examples,NodeSDK/bin,Profiles}
cp "$scripts/msys.json" "$scripts/cross-clang" .
cp "$project/project.json" source/
cp "$project/LICENSE" out/
printf '%s\n' "$version" > out/Resources/Aperture.version
"$project/scripts/build-updater.sh" Windows-x64 "$work/out/aperture-update.exe"
"$project/scripts/build-mcp.sh" Windows-x64 "$work/out/Resources/aperture-mcp.exe"
chmod +x cross-clang
python3 "$scripts/fetch.py"
rsync -a --exclude .teyra --exclude .DS_Store "$project"/{src,examples,macos,windows} source/
if [ -n "${APERTURE_SDK_APP:-}" ]; then
    python3 "$project/scripts/reuse-sdk.py" Windows-x64 "$work/out"
else
    rsync -a --exclude .teyra --exclude .git --exclude .DS_Store "$teyra"/{compiler,extensions,runtime,third_party,std,native,tools} tool/
    mkdir -p "$work/out/Resources/Licenses"
    cp "$teyra/LICENSE" "$work/out/Resources/Licenses/Teyra.txt"
fi

cp source/examples/*/*.yasip-plugin source/examples/*/*.aplugin out/Resources/Examples/
cp source/src/aperture/assets/LICENSE-M42.txt out/Resources/
clang source/windows/icon.c -I"$cairo/include/cairo" -L"$cairo/lib" -lcairo -o assets/icon
(cd assets && ./icon && x86_64-w64-mingw32-windres -i ../source/windows/app.rc -O coff -o app.res)
cp assets/aperture.ico out/Resources/aperture.ico
clang source/windows/profiles.c -I"$cms/include" -L"$cms/lib" -llcms2 -o assets/profiles
(cd out/Resources/Profiles && "$work/assets/profiles")
"${APERTURE_MINGW_CC:-x86_64-w64-mingw32-gcc}" -municode -Wall -O2 -s source/macos/git-reader.c -Ideps/libgit2-winhttp/ucrt64/include -Ldeps/libgit2-winhttp/ucrt64/lib -lgit2 -o out/Resources/NodeSDK/bin/git-reader.exe
bash "$scripts/build-compute.sh"
"${APERTURE_MINGW_CC:-x86_64-w64-mingw32-gcc}" -O2 -Wall -shared -s source/windows/desktop.c source/windows/dialog.c \
    -Ideps/sdl3/ucrt64/include -Ldeps/sdl3/ucrt64/lib -lSDL3 -o out/aperture_desktop.dll -luser32 -lcomctl32 -lole32 -lshell32 -luuid
"${APERTURE_MINGW_CC:-x86_64-w64-mingw32-gcc}" -O2 -Wall -shared -s source/windows/export.c -Ideps/libpng/ucrt64/include -Ideps/zlib/ucrt64/include -Ideps/libjpeg-turbo/ucrt64/include -Ldeps/libpng/ucrt64/lib -Ldeps/libjpeg-turbo/ucrt64/lib -lpng16 -ljpeg -o out/aperture_export.dll
"${APERTURE_MINGW_CC:-x86_64-w64-mingw32-gcc}" -Wall -O2 -s -shared source/windows/wasm.c \
    -Ideps/libwasmtime/ucrt64/include -Ldeps/libwasmtime/ucrt64/lib -lwasmtime -o out/aperture_wasm.dll
compile() {
    "$compiler" build "$1" --target "$target" --prod -o "$work/out/$2" "${@:3}"
}
# Each compiler invocation uses its own entry directory for the build lock.
# The editor and CLI share an entry directory, so build those in order.
sdk_job=""
if [ -z "${APERTURE_SDK_APP:-}" ]; then
    python3 "$scripts/prepare_ui.py" tool/native/ui/desktop
    (cd tool && compile native/ui/desktop/aperture.te teyra_ui_native.dll --lib)
    bash "$scripts/build-sdk.sh" "$compiler" "$target" &
    sdk_job=$!
fi
app_status=0
(cd source && export APERTURE_GUI=1 && compile src/main.te Aperture.exe) || app_status=$?
if [ "$app_status" = 0 ]; then
    (cd source && compile src/cli.te aperture-cli.exe) || app_status=$?
fi
if [ -n "$sdk_job" ]; then wait "$sdk_job"; fi
if [ "$app_status" != 0 ]; then exit "$app_status"; fi
if [ -n "${APERTURE_PERF_BASELINE:-}" ]; then
    (cd source && compile windows/check-wires.te check-wires.exe)
    (cd source && compile windows/check-scroll.te check-scroll.exe)
fi
python3 "$scripts/bundle.py"
python3 "$scripts/package.py" "$project/dist/Aperture-$version-Windows-x64.zip"
