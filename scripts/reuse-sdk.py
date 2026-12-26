"""Stage only the platform-specific Teyra components of a trusted release."""
import hashlib
import json
from pathlib import Path, PurePosixPath
import os
import re
import sys
import zipfile

target, destination = sys.argv[1:]
dest = Path(destination)
host = Path(os.environ['APERTURE_SDK_APP'])/'Contents/Resources'
assets = Path(os.environ['APERTURE_SDK_ARCHIVES'])
tag = (host/'Aperture.version').read_text().strip()
if target not in ('Linux-x64', 'Windows-x64') or not re.fullmatch(r'\d+\.\d+\.\d+',tag):
    sys.exit('Invalid bootstrap platform or version')
name = f'Aperture-{tag}-{target}.zip'
path = assets/name
digest = hashlib.sha256(path.read_bytes()).hexdigest()
if (assets/'SHA256SUMS').read_text().splitlines().count(digest+'  '+name) != 1:
    sys.exit('Invalid archive checksum for '+name)

ui = 'teyra_ui_native.dll' if target == 'Windows-x64' else 'libteyra_ui_native.so'
sdk = 'Resources/NodeSDK/bin/'
compiler = sdk + ('teyra.exe' if target == 'Windows-x64' else 'teyra')
manifest = sdk+'std/.teyra-standard-bundle.json'
license_file = 'Resources/Licenses/Teyra.txt'

with zipfile.ZipFile(path) as archive:
    if archive.read('Aperture/Resources/Aperture.version').decode().strip() != tag:
        sys.exit('Mismatched bootstrap SDK')
    modules = json.loads(archive.read('Aperture/'+manifest))['modules']
    files = {ui: None, compiler: None, manifest: None, license_file: None}
    for module in modules:
        source = module['source']
        rel = PurePosixPath(source)
        if not rel.parts or rel.is_absolute() or str(rel)!=source or '..' in rel.parts or '\\' in source:
            sys.exit('Invalid SDK module path')
        files[sdk+'std/'+source] = module['sha256']
    for file, checksum in files.items():
        data = archive.read('Aperture/'+file)
        output = dest/file
        if not data or (checksum and hashlib.sha256(data).hexdigest() != checksum):
            sys.exit('Invalid bootstrap component '+file)
        output.parent.mkdir(parents=True,exist_ok=True)
        with output.open('xb') as stream:
            stream.write(data)
        output.chmod(0o755 if file in (compiler,ui) else 0o644)
print(f'Reused the Teyra UI, compiler and {len(modules)} matching modules from {name}')
