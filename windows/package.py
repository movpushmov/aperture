#!/usr/bin/env python3
"""Build an executable-only portable ZIP with the complete Teyra node SDK."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

source = Path('out')
target = Path(sys.argv[1]).resolve()
target.parent.mkdir(exist_ok=True,parents=True)
if not (source/'Resources/NodeSDK/bin/std/.teyra-standard-bundle.json').is_file():
    sys.exit('Missing matching Teyra standard library')
def stage(file, dest):
    # Native debug tables contain absolute checkout paths.
    subprocess.run(['x86_64-w64-mingw32-strip','--strip-debug','-o',str(dest),str(file)],check=True)
    if not dest.stat().st_size:
        sys.exit(f'Could not stage {file}')

with tempfile.TemporaryDirectory(dir=target.parent) as temp:
    folder = Path(temp)/'Aperture'
    resources = folder/'Resources'
    shutil.copytree(source/'Resources',resources,ignore=shutil.ignore_patterns('.teyra','.DS_Store','._*'))
    native = resources/'Runtime'
    native.mkdir()
    sdk = Path('Resources/NodeSDK/bin')
    for name in ('teyra.exe','git-reader.exe'):
        stage(source/sdk/name,folder/sdk/name)
    for name in ('Aperture.exe','aperture-cli.exe','teyra_ui_native.dll'):
        stage(source/name,folder/name)
    for name in ('aperture-update.exe','LICENSE'):
        shutil.copyfile(source/name,folder/name)
    for dll in source.glob('*.dll'):
        if dll.name!='teyra_ui_native.dll':
            shutil.copyfile(dll,native/dll.name)
    readme = Path(__file__).with_name('README.txt').read_text()
    (folder/'README.txt').write_bytes(readme.replace('\n','\r\n').encode('utf-8-sig'))
    for name in ['aperture_desktop.dll','aperture_compute.dll','aperture_export.dll','aperture_wasm.dll','SDL3.dll',
                 'libcfitsio-10.dll','libzstd.dll','liblz4.dll','zlib1.dll','wasmtime.dll','libpangocairo-1.0-0.dll']:
        if not (native/name).is_file():
            sys.exit(f'Missing runtime {name}')
    for name in ['teyra.exe','opt.exe','wasm-ld.exe','llvm-objdump.exe','git-reader.exe']:
        if not (folder/sdk/name).is_file():
            sys.exit(f'Missing node SDK component {name}')
    pe = subprocess.check_output(['x86_64-w64-mingw32-objdump','-p',str(folder/'Aperture.exe')],text=True,errors='replace')
    if not all(key in pe for key in ['pei-x86-64','(Windows GUI)','Resource Directory [.rsrc]','0000000004000000']):
        sys.exit('Check GUI subsystem, icon and stack size')
    archive = Path(temp)/'release.zip'
    with zipfile.ZipFile(archive,'w',zipfile.ZIP_DEFLATED,compresslevel=7) as output:
        for path in sorted(folder.rglob('*')):
            if path.is_file():
                output.write(path,path.relative_to(temp).as_posix())
    with zipfile.ZipFile(archive) as check:
        error=check.testzip()
        if error:
            sys.exit(f'ZIP validation failed for {error}')
    if baseline := os.environ.get('APERTURE_PERF_BASELINE'):
        subprocess.run([sys.executable, '-B', str(Path(__file__).with_name('performance.py')),
                        baseline, str(archive), '--wires', str(source/'check-wires.exe'),
                        '--scroll', str(source/'check-scroll.exe')], check=True)
    os.replace(archive,target)
print(target, target.stat().st_size,hashlib.sha256(target.read_bytes()).hexdigest())
