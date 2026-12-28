#!/bin/bash
# Run from the Windows staging directory, alongside deps/ and out/.
set -euo pipefail
src="$(cd "$(dirname "$0")" && pwd)"
sdl=deps/sdl3/ucrt64
mkdir -p assets out
glslangValidator -D -V -S comp -e main --vn blur_spirv -o assets/blur-spirv.h "$src/../src/native/pixels.hlsl"
xxd -i -n blur_hlsl "$src/../src/native/pixels.hlsl" > assets/blur-source.h
"${APERTURE_MINGW_CC:-x86_64-w64-mingw32-gcc}" -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000000 -O3 -ffp-contract=off -Wall -Wextra -Werror -shared -s \
    -Iassets -I"$sdl/include" "$src/compute.c" "$src/../src/native/gpu-sdl.c" "$src/fits.c" "$src/d3d11-filter.c" "$src/wire.c" "$src/live.c" "$src/frame-cache.c" -ldxguid -L"$sdl/lib" -lSDL3 -lbcrypt -o out/aperture_compute.dll
