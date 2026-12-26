#!/bin/bash
# Called in the private staging directory created by build-windows.sh.
set -euo pipefail
work="$PWD"
compiler="$1"
target="$2"
sdk="$work/out/Resources/NodeSDK/bin"
driver="$compiler"
limits=compiler/native/stack_usage.te
# This revision gives standalone Windows processes the 384 KiB library
# budget. Our compiler process owns its main thread and reserves 64 MiB.
# Allow a 2 MiB call path (1/32 of that stack) in the build driver. Never
# change the source used for the distributed compiler or for the editor.
if [[ "$(shasum -a 256 "tool/$limits" | cut -d' ' -f1)" == fc93c8b796af0322fbc3d30495782c507c05f244d700abea86a8ac29d43e07ea ]]; then
    grep -Fq -- '-Wl,--stack,67108864' "$TEYRA_CLANG"
    mkdir -p bootstrap/host bootstrap/bin
    rsync -a --exclude .teyra tool/{compiler,extensions,runtime,third_party,std,native} bootstrap/host/
    awk '
        /if standalone && \(os == "macos" \|\| os == "linux"\)/ {
            print "    if standalone && os == \"windows\" {"
            print "        return new StackBudget { target: os, frame: 256 * 1024, path: 2 * 1024 * 1024 };"
            print "    }"
            changed++
        }
        { print }
        END { if (changed != 1) exit 1 }
    ' "tool/$limits" > "bootstrap/host/$limits"
    driver="$work/bootstrap/bin/teyra"
    (cd bootstrap/host && unset TEYRA_CLANG && "$compiler" build compiler/main.te --release -o "$driver")
fi

# A freshly self-hosted compiler may have a different embedded catalog
# from the installed macOS binary. Generate its own manifest from source.
(cd tool && unset TEYRA_CLANG && "$compiler" run tools/generate_std_bundle.te -- --project "$work/tool")
python3 "$(dirname "$0")/../scripts/stage-std.py" tool/std "$sdk/std"
if [[ "$driver" != "$compiler" ]]; then
    rsync -a "$sdk/std" bootstrap/bin/
    export TEYRA_STD_BUNDLE="$sdk/std"
fi
(cd tool && "$driver" build compiler/main.te --target "$target" --release -o "$sdk/teyra.exe")
reserve=$(x86_64-w64-mingw32-objdump -p "$sdk/teyra.exe" | awk '$1 == "SizeOfStackReserve" {print $2}')
if [[ "$reserve" != 0000000004000000 ]]; then
    echo "Unexpected stack reservation for the Windows node compiler" >&2
    exit 1
fi
