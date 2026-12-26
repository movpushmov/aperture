#!/bin/sh
set -eu
cd "$(dirname "$0")"
teyra="${APERTURE_TEYRA:-${YASIP_COMPILER:-teyra}}"
clang="${APERTURE_CLANG:-/opt/homebrew/opt/llvm/bin/clang}"
ld="${APERTURE_WASM_LD:-/opt/homebrew/opt/lld/bin/wasm-ld}"
cli="${APERTURE_CLI:-../../dist/aperture-cli}"
tmp="$(mktemp -d)"
tmp="$(cd "$tmp" && pwd -P)"
trap 'rm -rf "$tmp"' EXIT
build_filter() {
    name="$1"
    "$teyra" emit-ir "$name.te" --lib --target wasm32-unknown-unknown -o "$tmp/$name.ll"
    "$clang" --target=wasm32-unknown-unknown -nostdlib -flto -O3 "-fuse-ld=$ld" \
        -Wl,--no-entry,--strip-all,--export=yasip_alloc,--export=yasip_process,--max-memory=1048576 \
        -o "$tmp/$name.wasm" "$tmp/$name.ll" tile.c "-DRADIUS=$2" "$3"
    "$cli" plugin pack "$name.json" "$tmp/$name.wasm" "$tmp/$4-$name.aplugin"
    chmod 644 "$tmp/$4-$name.aplugin"
    mv "$tmp/$4-$name.aplugin" .
}
build_filter micro   1 -DRGB  01
build_filter halo    4 -DMONO 02
build_filter soft    6 -DRGB  03
build_filter sho     0 -DMONO 04
build_filter profile 1 -DMONO 05
