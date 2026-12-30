"""Build a relocatable x86_64 sysroot from SHA-256 pinned Debian 13 packages."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import hashlib
import json
import os
import shutil
import subprocess
import sys

tar = shutil.which('bsdtar') or 'tar'
packages = json.loads(Path(__file__).with_name('debian.json').read_text())
cache = Path(os.getenv("APERTURE_LINUX_CACHE", ".cache/linux")).resolve()
cache.mkdir(parents=True, exist_ok=True)


def fetch(name):
    source, digest = packages[name]
    file = cache / Path(source).name
    urls = [source] if name == 'wasmtime' else [
        'https://deb.debian.org/debian/' + source,
        'https://ftp.debian.org/debian/' + source,
    ]
    for url in urls:
        if file.is_file() and hashlib.sha256(file.read_bytes()).hexdigest() == digest:
            break
        subprocess.run(['curl', '-fsSL', '--proto', '=https', '--retry', '2',
                        '--max-time', '1800', url, '-o', file], check=False)
    if not file.is_file() or hashlib.sha256(file.read_bytes()).hexdigest() != digest:
        raise SystemExit(f'Package unavailable or corrupt: {name}')
    print('OK', name, flush=True)
    return file


def extract(root, name, file):
    root.mkdir(parents=True, exist_ok=True)
    if name == 'wasmtime':
        dest = root / 'wasmtime'
        dest.mkdir(exist_ok=True)
        subprocess.run([tar, 'xf', file, '-C', dest, '--strip-components=1'], check=True)
        return
    # bsdtar reads the ar wrapper as well as xz/zstd compressed tar files.
    member = next(s for s in subprocess.check_output([tar, 'tf', file], text=True).splitlines()
                  if s.startswith('data.tar.'))
    with subprocess.Popen([tar, '-xOf', file, member], stdout=subprocess.PIPE) as ar:
        subprocess.run([tar, '-xf', '-', '-C', root, './usr'], stdin=ar.stdout, check=True)
        if ar.wait():
            raise SystemExit(f'Cannot open {name}')


if __name__ == '__main__':
    with ThreadPoolExecutor(max_workers=int(os.getenv('APERTURE_BUILD_JOBS', '6'))) as pool:
        for pkg, file in zip(packages, pool.map(fetch, packages)):
            extract(Path(sys.argv[1]), pkg, file)
