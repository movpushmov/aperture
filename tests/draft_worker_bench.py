"""Exercise final slider previews in a persistent worker with synthetic FITS data.

Includes the IPC, FITS verification, selected channel transfer, histogram and
preview file write. Does not include debounce, UI raster upload or painting.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
import tempfile
import time

from graph_worker_bench import write_frame


def check(executable, root, edge, runs, backend):
    source = root / 'field.fits'
    write_frame(source, edge, edge)
    digest = hashlib.sha256(source.read_bytes()).hexdigest()
    cache = root / '.yasip-batch-cache' / 'objects'
    cache.mkdir(parents=True)
    obj = cache / (digest + '.fits')
    source.replace(obj)
    item = dict(path=str(obj), bytes=obj.stat().st_size, sha256=digest)
    home = str(root)
    env = dict(os.environ, APERTURE_HOME=home, HOME=home, TMPDIR=home + os.sep,
               TEMP=home, TMP=home, APERTURE_LIVE="1")
    sequence = 0

    def preview(value, scale=100, fail=False):
        nonlocal sequence
        sequence += 1
        job = root / 'draft.json'
        out = root / ('out%d' % sequence)
        raw = out.with_suffix('.rgba')
        tone = dict(channel='rgb', points=[], midtones=value)
        node = dict(id=2, kind='stretch', title='Levels', x=0, y=0, settings=dict(tones=[tone]))
        prefs = dict(backend=backend, memoryGB=2, threads=2, previewScale=scale)
        job.write_text(json.dumps(dict(item=item, mask=False, prefs=prefs, draft=node)), encoding='utf8')
        command = ['--aperture-graph-preview', str(job), str(out), str(raw)]
        start = time.perf_counter_ns()
        proc.stdin.write((json.dumps(command) + '\n').encode())
        proc.stdin.flush()
        line = proc.stdout.readline()
        elapsed = (time.perf_counter_ns() - start) / 1e6
        if not line:
            raise RuntimeError('Preview worker terminated')
        error = json.loads(line)
        if fail:
            if not error or raw.exists() or out.exists():
                raise ValueError('Stale draft accepted after invalidation')
            return
        if error:
            raise RuntimeError(f'Preview failed: {error}')
        info = json.loads(out.read_bytes())
        if info['sourceWidth'] != edge or info['sourceHeight'] != edge:
            raise ValueError('Original dimensions lost')
        rgba = raw.read_bytes()
        if len(rgba) != info['width']*info['height']*4:
            raise ValueError('Incorrect output shape')
        return elapsed, info['width'], hashlib.sha256(rgba).hexdigest()

    with subprocess.Popen([executable, '--aperture-live-worker'], cwd=root, env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            cold, width, first = preview(0.35)
            warm, _, again = preview(0.35)
            if first != again:
                raise ValueError('Same request produced different images')
            times = []
            seen = set()
            for i in range(runs):
                elapsed, _, checksum = preview(0.21 + i * 0.5 / runs)
                times.append(elapsed)
                seen.add(checksum)
            if len(seen) != runs:
                raise ValueError('A parameter change did not reach its draft')
            if preview(0.35, 25)[1] >= width or preview(0.35)[2] != first:
                raise ValueError('Wrong draft scale or contents after switching resolution')
            print(f'{edge}x{edge} backend={backend}: first {cold:.2f} ms, repeat {warm:.2f} ms, '
                  f'{runs} edits median {statistics.median(times):.2f} ms, max {max(times):.2f} ms, '
                  f'RGBA {first[:12]}', flush=True)
            old = obj.stat()
            tmp = root / 'replacement.fits'
            with obj.open('rb') as src, tmp.open('wb') as dest:
                dest.write(src.read())
                dest.seek(2880)
                dest.write(b'\x00' * 256)
            tmp.replace(obj)
            os.utime(obj, ns=(old.st_atime_ns, old.st_mtime_ns))
            preview(0.35, fail=True)
            obj.unlink()
            preview(0.35, fail=True)
            print('Draft scale, atomic replacement and deletion passed', flush=True)
        finally:
            proc.stdin.close()
            try:
                proc.wait(timeout=15)
            except subprocess.TimeoutExpired:
                proc.kill()
                raise


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('executable', type=Path)
    parser.add_argument('--edge', type=int, default=4096)
    parser.add_argument('--runs', type=int, default=12)
    parser.add_argument('--backend', type=int, default=1, choices=(0, 1, 2))
    args = parser.parse_args()
    if not 64 <= args.edge <= 8192 or not 1 <= args.runs <= 100:
        parser.error('Use edge 64 to 8192 and runs 1 to 100')
    with tempfile.TemporaryDirectory(prefix='aperture-slider-') as d:
        check(args.executable.resolve(strict=True), Path(d).resolve(), args.edge, args.runs, args.backend)
