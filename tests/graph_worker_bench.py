"""Measure cold and cached graph runs using a built Aperture or CLI executable.

Invoke with python3 tests/graph_worker_bench.py path/to/aperture-cli
Use --large for 1536 x 1024 or --edge 4096 to exercise the 3 GiB worker budget.
Timing includes process startup. Progress counts are sampled, not an I/O trace.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time


def write_frame(path, width, height, channels=1):
    cards = [
        'SIMPLE  =                    T',
        'BITPIX  =                  -32',
        f'NAXIS   = {2 if channels == 1 else 3:20d}',
        f'NAXIS1  = {width:20d}',
        f'NAXIS2  = {height:20d}',
        *([f'NAXIS3  = {channels:20d}'] if channels != 1 else []),
        'END',
    ]
    # A deterministic, non-uniform Float32 image with no user data.
    samples = b''.join(struct.pack('>f', (i * 191 % 2053) / 2053) for i in range(2053))
    with path.open('wb') as frame:
        frame.write(''.join(card.ljust(80) for card in cards).ljust(2880).encode('ascii'))
        repeats, extra = divmod(width * height * channels, 2053)
        for _ in range(repeats):
            frame.write(samples)
        frame.write(samples[:extra * 4])
        frame.write(bytes(-frame.tell() % 2880))


def fan_out(src, count):
    nodes = [dict(id=1, kind='source', title='Source', settings={}, path=str(src), x=0, y=0, frame=0)]
    edges = []
    for i in range(2, count, 2):
        y = 224 * (i // 2)
        nodes.append(dict(id=i, title='Levels', kind='stretch', x=211, y=y,
                          settings=dict(value=0.38 + (i % 7) * 0.02)))
        nodes.append(dict(id=i + 1, kind='image', title='Result', x=422, y=y, settings={}))
        edges.extend([{'from': 1, 'to': i, 'port': 'image'}, {'from': i, 'to': i + 1, 'port': 'image'}])
    return dict(title='Probe', nodes=nodes, edges=edges, selected=1)


def measure(executable, folder, env, graph, threads):
    count = len(graph['nodes'])
    request = folder / 'request.json'
    prefs = dict(backend=1, disk=False, memoryGB=3, threads=threads)
    request.write_text(json.dumps(dict(graph=graph, prefs=prefs, target=0)), encoding='utf-8')
    cache = folder / f'cache-{count}-{threads}'
    first = None
    for trial in range(3):
        progress = folder / f'out-{count}-{threads}-{trial}.json'
        args = [executable, '--aperture-graph-worker', request, cache, progress]
        seen = set()
        start = time.perf_counter()
        with subprocess.Popen(args, cwd=folder, env=env) as job:
            while job.poll() is None:
                if time.perf_counter() - start > 120:
                    job.kill()
                    raise TimeoutError('The graph worker did not exit within 120 seconds')
                try:
                    seen.add(progress.stat().st_mtime_ns)
                except FileNotFoundError:
                    pass
                time.sleep(0.003)
            elapsed = time.perf_counter() - start
            if job.returncode:
                raise subprocess.CalledProcessError(job.returncode, args)

        result = json.loads(progress.read_text(encoding='utf-8'))
        if not result['complete'] or result['finished'] != count or result['failed']:
            failures = [(r['id'], r.get('detail', '')) for r in result['results'] if r.get('state') == 'failed']
            raise ValueError(f'Incomplete graph or failed operation {failures[:4]}')
        rows = [(r['id'], r['lane'], r['artifact']['sha256']) for r in result['results']]
        if len(rows) != count or len(set(row[:2] for row in rows)) != count:
            raise ValueError('A graph output was omitted or repeated')
        if trial and (rows != first or result['reused'] != count):
            raise ValueError('Cached outputs differ from the initial run')
        first = rows
        checksum = hashlib.sha256(json.dumps(rows).encode()).hexdigest()[:12]
        print(count, threads, trial, round(elapsed * 1000, 1), len(seen),
              len(list(cache.rglob('*.fits'))), result['reused'], checksum, flush=True)
    return first


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('executable', type=Path)
    size = parser.add_mutually_exclusive_group()
    size.add_argument('--large', action='store_true', help='Use a 1536 x 1024 image and 15 nodes')
    size.add_argument('--edge', type=int, help='Use a square image and 15 nodes (1 to 8192 pixels)')
    args = parser.parse_args()
    if args.edge is not None and not 1 <= args.edge <= 8192:
        parser.error('--edge must be between 1 and 8192')
    exe = args.executable.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix='aperture-worker-bench-') as tmp:
        folder = Path(tmp).resolve()
        env = dict(os.environ, APERTURE_HOME=tmp, HOME=tmp, TMPDIR=tmp + os.sep, TEMP=tmp, TMP=tmp)
        src = folder / 'sample.fits'
        width, height = (1536, 1024) if args.large else (72, 60)
        if args.edge:
            width = height = args.edge
        write_frame(src, width, height)
        print('nodes threads trial ms sampled_updates files reused digest', flush=True)
        scenarios = [(15, 1), (15, 3)] if args.large or args.edge else [(15, 3), (127, 1), (127, 3), (511, 1), (511, 3)]
        outputs = {}
        for count, threads in scenarios:
            results = measure(exe, folder, env, fan_out(src, count), threads)
            if outputs.setdefault(count, results) != results:
                raise ValueError('Results differ between worker configurations')


if __name__ == '__main__':
    main()
