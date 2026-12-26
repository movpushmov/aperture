"""Stage the ELF runtime and self-contained Teyra/WASM toolchain."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

root, out = (Path(s).resolve() for s in sys.argv[1:])
resources = out / "Resources"
runtime = resources / "Runtime"
sdk = resources / "NodeSDK"
licenses = resources / "Licenses"
lib = root / "usr/lib/x86_64-linux-gnu"
strip = Path(os.environ['LLVM_PREFIX']) / "bin/llvm-strip"

for binary in [out/"Aperture", out/"aperture-cli", out/"libteyra_ui_native.so",
               sdk/"bin/teyra", sdk/"bin/git-reader", *runtime.glob('libaperture_*.so')]:
    subprocess.run([strip, '--strip-debug', binary], check=True)

for name in ['libcfitsio.so.10', 'libzstd.so.1', 'liblz4.so.1', 'libSDL3.so.0',
             'libpng16.so.16', 'libjpeg.so.62', 'libz.so.1', 'libbz2.so.1.0']:
    shutil.copyfile(lib / name, runtime / name)
shutil.copyfile(root/'wasmtime/lib/libwasmtime.so', runtime/'libwasmtime.so')
shutil.copyfile(root/'wasmtime/LICENSE', licenses/'Wasmtime.txt')

(sdk/'lib').mkdir(exist_ok=True)
(sdk/'libexec').mkdir(exist_ok=True)
for name in ['libgit2.so.1.9', 'libhttp_parser.so.2.9', 'libmbedcrypto.so.16',
             'libmbedx509.so.7', 'libmbedtls.so.21', 'libssh2.so.1', 'libLLVM.so.19.1',
             'libz3.so.4', 'libedit.so.2', 'libffi.so.8', 'libtinfo.so.6', 'libxml2.so.2',
             'libicuuc.so.76', 'libicudata.so.76', 'liblzma.so.5', 'libbsd.so.0',
             'libmd.so.0', 'libzstd.so.1', 'libz.so.1']:
    shutil.copyfile(lib/name, sdk/'lib'/name)

# Bind the LLVM search path to each tool, without affecting the editor.
for tool in ['opt', 'llvm-objdump', 'wasm-ld']:
    shutil.copy(root/'usr/lib/llvm-19/bin'/tool, sdk/'libexec'/tool)
    wrapper = sdk/'bin'/tool
    wrapper.write_text('#!/bin/sh\nhere="${0%/*}"\nexport LD_LIBRARY_PATH="$here/../lib"\n'
                       f'exec "$here/../libexec/{tool}" "$@"\n')
    wrapper.chmod(0o755)
for copyright in sorted((root/'usr/share/doc').glob('*/copyright')):
    if copyright.is_file():
        shutil.copyfile(copyright, licenses/(copyright.parent.name + '.txt'))
shutil.copyfile(Path(__file__).with_name('debian.json'), licenses/'debian.json')
