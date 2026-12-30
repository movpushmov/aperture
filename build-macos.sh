#!/bin/sh
set -eu

cd "$(dirname "$0")"
if [ -n "${APERTURE_SDK_APP:-}" ]; then
    sdk_app="$(cd "$APERTURE_SDK_APP/Contents" && pwd)"
    compiler="$sdk_app/Resources/NodeSDK/bin/teyra"
    export TEYRA_UI_LIBRARY="$sdk_app/MacOS/libteyra_ui_native.dylib"
else
    compiler="${YASIP_COMPILER:-${TEYRA_ROOT:+$TEYRA_ROOT/bin/teyra}}"
    compiler="${compiler:-$(command -v teyra)}"
fi
version=$(python3 scripts/version.py)
native_arch="$(/usr/bin/uname -m)"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

mkdir -p dist
staging="$(mktemp -d dist/.yasip-build.XXXXXX)"
trap 'rm -rf "$staging"' EXIT

stage_codec() {
    codec="$1"
    library="$2"
    notice="$3"
    requested_prefix="$4"
    codec_prefix="$requested_prefix"
    if [ -z "$codec_prefix" ] && command -v brew >/dev/null 2>&1; then
        codec_prefix="$(brew --prefix "$codec" 2>/dev/null || true)"
    fi
    if [ -z "$codec_prefix" ]; then
        case "$native_arch" in
            arm64) codec_prefix="/opt/homebrew/opt/$codec" ;;
            x86_64) codec_prefix="/usr/local/opt/$codec" ;;
            *) fail "Unsupported macOS architecture $native_arch" ;;
        esac
    fi
    if [ -z "$requested_prefix" ] && [ -f "dist/$library" ] && [ -s "dist/$notice" ]; then
        original="dist/$library"
        cp "dist/$notice" "$staging/$notice"
    elif [ -f "$codec_prefix/lib/$library" ]; then
        original="$codec_prefix/lib/$library"
        case "$codec" in
            zstd) cp "$codec_prefix/LICENSE" "$staging/$notice" ;;
            lz4)
                if [ -f "$codec_prefix/lib/LICENSE" ]; then
                    cp "$codec_prefix/lib/LICENSE" "$staging/$notice"
                else
                    # The public header includes the complete BSD library notice.
                    sed -n '1,/^[[:space:]]*\*\//p' "$codec_prefix/include/lz4.h" > "$staging/$notice"
                    grep -q 'THIS SOFTWARE IS PROVIDED' "$staging/$notice" || fail "Missing LZ4 library license"
                fi ;;
            cfitsio)
                for license in "$codec_prefix/License.txt" "$codec_prefix/LICENSE" "$codec_prefix/licenses/License.txt" "$codec_prefix/share/doc/cfitsio/License.txt"; do
                    if [ -f "$license" ]; then cp "$license" "$staging/$notice"; break; fi
                done
                [ -s "$staging/$notice" ] || fail "Missing CFITSIO license in $codec_prefix" ;;
        esac
    else
        fail "Cannot find $library in $codec_prefix. Install $codec or set its YASIP prefix."
    fi
    /usr/bin/lipo "$original" -verify_arch "$native_arch" || fail "$library needs a $native_arch slice"
    bundled="$staging/$library"
    if [ "$(/usr/bin/lipo "$original" -archs)" = "$native_arch" ]; then
        cp -L "$original" "$bundled"
    else
        /usr/bin/lipo "$original" -thin "$native_arch" -output "$bundled"
    fi
    chmod u+w "$bundled"
    install_name="@rpath/$library"
    if [ "$(/usr/bin/otool -D "$bundled" | sed -n '2p')" != "$install_name" ]; then
        /usr/bin/install_name_tool -id "$install_name" "$bundled"
    fi
    linked="$(/usr/bin/otool -L "$bundled" | awk -v own="$install_name" '
        NR > 1 && $1 != own && $1 !~ /^\/usr\/lib\// && $1 !~ /^\/System\/Library\// { print $1 }
    ')"
    [ -z "$linked" ] || fail "$library links to non-system libraries: $linked"
    /usr/bin/codesign --force --sign - "$bundled"
    /usr/bin/codesign --verify --strict "$bundled"
}

stage_codec zstd libzstd.1.dylib LICENSE-Zstandard.txt "${YASIP_ZSTD_PREFIX:-}"
if [ -z "${YASIP_CFITSIO_PREFIX:-}" ]; then
    YASIP_CFITSIO_PREFIX="$PWD/$staging/cfitsio"
    scripts/cfitsio.sh "$YASIP_CFITSIO_PREFIX"
fi
stage_codec cfitsio libcfitsio.dylib LICENSE-CFITSIO.txt "$YASIP_CFITSIO_PREFIX"
stage_codec lz4 liblz4.1.dylib LICENSE-LZ4.txt "${YASIP_LZ4_PREFIX:-}"

app="$staging/Aperture.app"
bundle="$app/Contents"
"$compiler" build src/main.te --prod -o "$staging/Aperture"
"$compiler" build src/cli.te --prod -o "$staging/yasip-cli"
for program in Aperture yasip-cli; do
    /usr/bin/strip -S "$staging/$program"
    if [ "$(/usr/bin/lipo "$staging/$program" -archs)" != "$native_arch" ]; then
        fail "$program must contain one $native_arch slice"
    fi
done
/usr/bin/codesign --force --sign - "$staging/yasip-cli"
/usr/bin/codesign --verify --strict "$staging/yasip-cli"
mkdir -p "$bundle/MacOS"
cp "$staging/Aperture" "$staging/libteyra_ui_native.dylib" "$staging/libzstd.1.dylib" "$staging/libcfitsio.dylib" "$staging/liblz4.1.dylib" "$bundle/MacOS/"
xxd -i -n aperture_shader src/native/pixels.hlsl > "$staging/aperture-shader.h"
/usr/bin/xcrun clang -I"$staging" -arch "$native_arch" -O3 -dynamiclib -install_name @rpath/libaperture_native.dylib \
    -framework AppKit -framework Metal -framework ImageIO -framework CoreGraphics -fobjc-arc -fblocks -ffp-contract=off macos/aperture-native.m src/native/posix-fits.c \
    -o "$bundle/MacOS/libaperture_native.dylib"
/usr/bin/codesign --force --sign - "$bundle/MacOS/libaperture_native.dylib"
/usr/bin/strip -S "$bundle/MacOS/libteyra_ui_native.dylib"
/usr/bin/codesign --force --sign - "$bundle/MacOS/libteyra_ui_native.dylib"
cp "$staging/yasip-cli" "$bundle/MacOS/aperture-cli"
scripts/build-mcp.sh macOS-arm64 "$PWD/$bundle/MacOS/aperture-mcp"
/usr/bin/codesign --force --sign - "$bundle/MacOS/aperture-mcp"
scripts/build-updater.sh macOS-arm64 "$PWD/$bundle/MacOS/aperture-update"
/usr/bin/codesign --force --sign - "$bundle/MacOS/aperture-update"
cp macos/Info.plist "$bundle/Info.plist"
mkdir -p "$bundle/Resources/Examples" "$staging/App.iconset"
/usr/bin/xcrun clang -Wall -Wextra -framework AppKit -fobjc-arc macos/icon.m -o "$staging/icon"
"$staging/icon" .github/assets/aperture.svg "$staging/App.iconset"
/usr/bin/iconutil --convert icns --output "$bundle/Resources/Aperture.icns" "$staging/App.iconset"
cp -R macos/en.lproj macos/ru.lproj "$bundle/Resources/"
cp "$staging"/LICENSE-*.txt LICENSE "$bundle/Resources/"
printf '%s\n' "$version" > "$bundle/Resources/Aperture.version"
cp src/aperture/assets/LICENSE-M42.txt "$bundle/Resources/"
git2="${APERTURE_GIT2_PREFIX:-/opt/homebrew/opt/libgit2}"
/usr/bin/xcrun clang -arch "$native_arch" -O2 -Wall -Wextra -I"$git2/include" -L"$git2/lib" \
    macos/git-reader.c -lgit2 -o "$staging/git-reader"
python3 macos/bundle-node-sdk.py "$bundle/Resources/NodeSDK" "$compiler" "$staging/git-reader"
mkdir "$staging/example-ids"
for example in examples/*/*.yasip-plugin examples/*/*.aplugin; do
    test -f "$example" || fail "No example plug-in bundles were found"
    manifest=$("$staging/yasip-cli" plugin validate "$example") || fail "Invalid example plug-in: $example"
    plugin_id=${manifest%% *}
    test ! -d "$staging/example-ids/$plugin_id" || fail "Duplicate example plug-in ID: $plugin_id"
    mkdir "$staging/example-ids/$plugin_id"
    destination="$bundle/Resources/Examples/${example##*/}"
    test ! -e "$destination" || fail "Duplicate example plug-in filename: ${example##*/}"
    /usr/bin/install -m 644 "$example" "$destination"
done
/usr/bin/codesign --force --sign - "$app"
/usr/bin/codesign --verify --deep --strict "$app"
# The nested project must support standalone WASM modules inside the app checkout.
"$bundle/Resources/NodeSDK/bin/teyra" check examples/teyra-gain/gain.te --lib --target wasm32-unknown-unknown
# Run the same pipeline as the editor with no developer tools on PATH.
mkdir "$staging/sdk-home"
env -i HOME="$PWD/$staging/sdk-home" TMPDIR="$PWD/$staging/sdk-home" PATH=/dev/null \
    "$staging/yasip-cli" node compile examples/teyra-gain/gain.te verify.test "SDK test" "$staging/check.anode" 1.2
test -s "$staging/check.anode" || fail "Bundled Teyra/WASM self-test failed"
ln -s yasip-cli "$staging/aperture-cli"

# Stage each complete item on the same filesystem, keeping replaceable backups
# until the CLI, its dependencies and the self-contained application are in place.
mkdir "$staging/previous"
installed=""
publish_item() {
    item="$1"
    if [ -e "dist/$item" ]; then mv "dist/$item" "$staging/previous/$item" || return 1; fi
    installed="$item $installed"
    mv "$staging/$item" "dist/$item"
}
for item in libzstd.1.dylib libcfitsio.dylib liblz4.1.dylib LICENSE-Zstandard.txt LICENSE-CFITSIO.txt LICENSE-LZ4.txt yasip-cli aperture-cli Aperture.app; do
    if ! publish_item "$item"; then
        for prior in $installed; do
            if [ -e "dist/$prior" ]; then mv "dist/$prior" "$staging/failed-$prior"; fi
            if [ -e "$staging/previous/$prior" ]; then mv "$staging/previous/$prior" "dist/$prior"; fi
        done
        fail "Could not publish $item"
    fi
done
