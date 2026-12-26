"""Ship exactly the Teyra SDK modules listed by the target compiler."""
from pathlib import Path
import hashlib
import json
import shutil
import sys

source, target = (Path(p).resolve() for p in sys.argv[1:])
manifest = source/'.teyra-standard-bundle.json'
target.mkdir(parents=True,exist_ok=True)
for module in json.loads(manifest.read_text())['modules']:
    name = Path(module['source'])
    if name.is_absolute() or '..' in name.parts:
        sys.exit('Invalid SDK module path')
    data = (source/name).read_bytes()
    if hashlib.sha256(data).hexdigest() != module['sha256']:
        sys.exit(f'Mismatched SDK module {name}')
    (target/name).parent.mkdir(parents=True,exist_ok=True)
    (target/name).write_bytes(data)
shutil.copyfile(manifest, target/manifest.name)
