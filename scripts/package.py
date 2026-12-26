"""Archive one desktop tree without Finder metadata, preserving executable bits."""
from pathlib import Path
import os
import sys
import tempfile
import zipfile

def package(folder, name, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as temp:
        archive = Path(temp)/'release.zip'
        with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as output:
            for path in sorted(folder.rglob('*')):
                if path.is_symlink():
                    raise ValueError(f'Unexpected link in package: {path}')
                if path.is_file() and path.name != '.DS_Store' and not path.name.startswith('._'):
                    output.write(path, (name/path.relative_to(folder)).as_posix())
        os.replace(archive, target)
    print(target, target.stat().st_size)

if __name__ == '__main__':
    source, name, destination = map(Path, sys.argv[1:])
    package(source, name, destination)
