#!/usr/bin/env python3
"""Resolve the transitive PE dependency set separately for the app and SDK."""
import os, re, shutil, subprocess, json, sys, zipfile
from pathlib import Path

assets = Path('out/Resources')
licenses = assets/'Licenses'
licenses.mkdir(exist_ok=True,parents=True)
sources = {p.name.lower():p for p in sorted(Path("deps").glob('*/ucrt64/bin/*')) if p.suffix.lower() in ('.dll','.exe')}
used=set()
missing=set()
def install(root,names):
    seen=set()
    local={p.name.lower():p for p in root.iterdir()}
    queue=[x.name.lower() for x in root.iterdir() if x.suffix.lower() in ('.dll','.exe')] + names.lower().split()
    while queue:
        name=queue.pop()
        if name in seen: continue
        seen.add(name)
        file=local.get(name,root/name)
        if name in sources:
            src=sources[name]
            file=root/src.name
            if not file.exists(): shutil.copy2(src,file)
            pkg=src.parts[1]
            used.add(pkg)
            notices=src.parents[1]/"share/licenses"
            if notices.exists():
                shutil.copytree(notices,licenses/pkg,dirs_exist_ok=True)
        elif not file.exists():
            if not name.startswith(('api-ms-','ext-ms-')): missing.add(name)
            continue
        pe=subprocess.check_output(['x86_64-w64-mingw32-objdump','-p',str(file)],text=True,errors='replace')
        if 'pei-x86-64' not in pe: sys.exit('not x64: '+str(file))
        queue.extend(x.lower() for x in re.findall('DLL Name: (\\S+)',pe))
    print(root,len(seen),'imports checked')

install(Path("out"),"SDL3.dll libcairo-2.dll libglib-2.0-0.dll libgobject-2.0-0.dll libpango-1.0-0.dll libpangocairo-1.0-0.dll libcfitsio-10.dll zlib1.dll libzstd.dll liblz4.dll wasmtime.dll")
install(assets/'NodeSDK/bin',"opt.exe wasm-ld.exe llvm-objdump.exe libgit2-1.9.dll")
index=json.loads(Path('msys.json').read_text())
(licenses/'MSYS2.json').write_text(json.dumps({k:index[k] for k in sorted(used)},indent=2))
system = set("""
advapi32.dll bcrypt.dll bcryptprimitives.dll comctl32.dll combase.dll crypt32.dll dnsapi.dll dwrite.dll
gdi32.dll imm32.dll iphlpapi.dll kernel32.dll msimg32.dll msvcrt.dll ntdll.dll ole32.dll oleaut32.dll
rpcrt4.dll secur32.dll setupapi.dll shell32.dll shlwapi.dll user32.dll usp10.dll version.dll
winhttp.dll winmm.dll wldap32.dll ws2_32.dll
""".split())
if missing - system:
    sys.exit("Unresolved Windows dependencies " + str(sorted(missing - system)))
for name in ('libidn2','libgit2-winhttp'):
    dest = licenses/name
    if not dest.exists() and os.getenv('APERTURE_SDK_RESOURCES'):
        # Some MinGW packages omit their upstream COPYING files. The SDK
        # archive was verified before reuse. Only take an exact package match.
        version = (Path(os.environ['APERTURE_SDK_RESOURCES'])/'Aperture.version').read_text().strip()
        archive = Path(os.environ['APERTURE_SDK_ARCHIVES'])/f'Aperture-{version}-Windows-x64.zip'
        with zipfile.ZipFile(archive) as seed:
            base = 'Aperture/Resources/Licenses/'
            if json.loads(seed.read(base+'MSYS2.json')).get(name) == index[name]:
                for file in seed.namelist():
                    if file.startswith(base+name+'/COPYING'):
                        dest.mkdir(exist_ok=True)
                        (dest/Path(file).name).write_bytes(seed.read(file))
    if not dest.exists() and sys.platform == 'darwin':
        brew = 'libgit2' if name=='libgit2-winhttp' else name
        base = Path(subprocess.check_output(['brew','--prefix',brew],text=True).strip())
        dest.mkdir()
        for notice in base.glob("COPYING*"):
            shutil.copyfile(notice,dest/notice.name)
for name in sorted(used):
    if not any(f.is_file() for f in (licenses/name).rglob('*')):
        sys.exit("Missing license for " + name)
