"""Verify masks through project save, graph cache, draft preview and FITS export.

Run with python3 tests/mask_graph_check.py path/to/Aperture [--auto].
"""

import argparse
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from graph_worker_bench import write_frame


WIDTH, HEIGHT = 12, 8
AREA = WIDTH * HEIGHT


def fixture(folder):
    nodes, edges = [], []

    def node(num, kind, settings=None, **extra):
        nodes.append(dict(id=num, kind=kind, title=kind, settings=settings or {}, **extra))

    def edge(src, dst, port='image'):
        edges.append({'from': src, 'to': dst, 'port': port})

    for num, channels in [(1, 3), (2, 1)]:
        path = folder / f'field-{num}.fits'
        write_frame(path, WIDTH, HEIGHT, channels)
        if num == 2:
            with path.open('r+b') as out:
                out.seek(2880)
                out.write(struct.pack('>6f', 0, 0.25, 0.5, 0.75, 1, 1) * (AREA // 6))
        node(num, 'source', path=str(path), frame=0, channels=channels)

    node(3, 'soften-mask', dict(radius=0))
    node(4, 'image', command='mask')
    edge(2, 3)
    edge(3, 4)
    hist = dict(tones=[dict(channel='rgb', points=[], midtones=0.25)])
    points = [dict(x=x, y=y) for x, y in [(0, 0), (0.4, 0.72), (1, 1)]]
    curves = dict(tones=[dict(channel='rgb', points=points)])
    for num, kind, settings in [(5, 'apply-mask', {}), (7, 'stretch', hist), (9, 'curves', curves),
                                (11, 'stretch', hist), (13, 'curves', curves)]:
        node(num, kind, settings)
        node(num + 1, 'image')
        edge(1, num)
        edge(num, num + 1)
        if num < 11:
            edge(4, num, 'mask')
    return dict(title='Masks', nodes=nodes, edges=edges, selected=5)


def samples(path, channels=3):
    data = Path(path).read_bytes()
    cards = [data[i:i + 80] for i in range(0, len(data), 80)]
    end = next(i for i, card in enumerate(cards) if card[:8] == b'END     ')
    if not any(card.startswith(b'BITPIX  =') and int(card[10:30]) == -32 for card in cards[:end]):
        raise ValueError('Expected Float32 FITS')
    return struct.unpack_from(f'>{AREA * channels}f', data, (end // 36 + 1) * 2880)


def exercise(exe, folder, backend):
    home = str(folder)
    env = dict(os.environ, APERTURE_HOME=home, HOME=home, TMPDIR=home + os.sep, TEMP=home, TMP=home,
               APERTURE_NODE_DIR=str(folder / 'nodes'), YASIP_PLUGIN_DIR=str(folder / 'plugins'))
    prefs = dict(backend=backend, disk=False, threads=2, memoryGB=3, previewScale=100)
    graph = fixture(folder)
    request = folder / 'request.json'

    def run(flag, payload, *paths):
        request.write_text(json.dumps(payload), encoding='utf-8')
        subprocess.run([exe, '--aperture-' + flag, *paths], cwd=folder, env=env, timeout=120, check=True)

    def export(mode, payload):
        path = folder / 'prepared'
        path.unlink(missing_ok=True)
        run('prepare-export', payload, folder, mode)
        return path

    def preview(num, **extra):
        info, pixels = folder / 'info.json', folder / 'pixels.rgba'
        info.unlink(missing_ok=True)
        pixels.unlink(missing_ok=True)
        run('graph-preview', dict(item=items[num], mask=False, prefs=prefs, scale={}, **extra),
            request, info, pixels)
        if pixels.stat().st_size != AREA * 4:
            raise ValueError('Incorrect preview dimensions')
        return pixels.read_bytes()

    previous = None
    for radius in (0, 2.5):
        next(n for n in graph['nodes'] if n['id'] == 3)['settings']['radius'] = radius
        path = export('project', dict(title='Masks', version=2, graphs=[graph]))
        graph = json.loads(path.read_text(encoding='utf-8'))['graphs'][0]
        nodes = {node['id']: node for node in graph['nodes']}
        if nodes[3]['settings']['radius'] != radius:
            raise ValueError('Blur radius changed when saving the graph')
        progress = folder / 'progress.json'
        for warm in (False, True):
            progress.unlink(missing_ok=True)
            run('graph-worker', dict(graph=graph, prefs=prefs, target=0), request, folder / 'cache', progress)
            report = json.loads(progress.read_text(encoding='utf-8'))
            if not report['complete'] or report['failed'] or (warm and report['reused'] != len(nodes)):
                raise ValueError(f'Graph failed or was recomputed on a warm cache: {report}')
            items = {row['id']: row['artifact'] for row in report['results']}
            source, mask = samples(items[1]['path']), samples(items[4]['path'], 1)
            if radius == 0 and mask != samples(nodes[2]['path'], 1):
                raise ValueError('Unblurred weights changed')
            if previous is not None and mask == previous:
                raise ValueError('Changing blur did not invalidate the mask')
            for result, control in [(6, None), (8, 12), (10, 14)]:
                original = source if control else (0.0,) * len(source)
                processed = samples(items[control]['path']) if control else source
                if processed == original:
                    raise ValueError('Ineffective control operation')
                actual = samples(items[result]['path'])
                for i, value in enumerate(actual):
                    expected = original[i] + mask[i % AREA] * (processed[i] - original[i])
                    if not math.isclose(value, expected, abs_tol=2e-6):
                        raise ValueError(f'Node {result}, sample {i}: {value} != {expected}')
                if warm:
                    draft = preview(1, draft=nodes[result - 1], overlay=items[4])
                    if max(abs(a - b) for a, b in zip(draft, preview(result))) > 1:
                        raise ValueError(f'Node {result}: draft and materialized previews differ')
                    path = export('image', dict(item=items[result], format='FITS', depth=32, space='sRGB'))
                    if samples(path) != actual:
                        raise ValueError(f'Node {result}: FITS export changed the samples')
        previous = mask
        print(f'Blur {radius:g} px: saved project, cold/warm RGB masks, Hist, Curves, previews and exports passed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('executable', type=Path)
    parser.add_argument('--auto', action='store_true', help='allow GPU acceleration')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='aperture-masks-') as tmp:
        exercise(args.executable.resolve(strict=True), Path(tmp).resolve(), 0 if args.auto else 1)
