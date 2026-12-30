from pathlib import Path
import concurrent.futures, hashlib, subprocess, sys, json, os, tempfile
cache = Path(os.environ.get('APERTURE_MSYS_CACHE','pkgs'))
def fetch(item):
    package,(name,sha)=item
    path=cache/name
    if not path.exists() or hashlib.sha256(path.read_bytes()).hexdigest()!=sha:
        for host in ['https://repo.msys2.org/mingw/ucrt64/', 'https://mirror.msys2.org/mingw/ucrt64/']:
            if subprocess.run(['curl','--retry','2','-fsSL','--max-time','1800',host+name,'-o',str(path)]).returncode==0 and hashlib.sha256(path.read_bytes()).hexdigest()==sha: break
        else: return package
    dest=Path('deps')/package
    dest.mkdir(parents=True,exist_ok=True)
    if sys.platform == 'darwin' and path.suffix == '.zst':
        # macOS bsdtar can close the zstd pipe before the decompressor has
        # finished. Check each step separately with a seekable temporary file.
        with tempfile.TemporaryFile(dir=dest) as archive:
            subprocess.run(['zstd', '-dc', '--', path], stdout=archive, check=True)
            archive.seek(0)
            subprocess.run(['tar', '-C', dest, '-xf', '-', 'ucrt64'], stdin=archive, check=True)
    else:
        subprocess.run(['tar', '-C', dest, '-xf', path, 'ucrt64'], check=True)
    print('OK',package,flush=True)
if __name__ == '__main__':
    lock = json.loads(Path('msys.json').read_text())
    cache.mkdir(parents=True,exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=int(os.getenv('APERTURE_BUILD_JOBS', '6'))) as pool:
        errors = [name for name in pool.map(fetch, lock.items()) if name]
    if errors:
        sys.exit('Missing or invalid packages ' + str(errors))
