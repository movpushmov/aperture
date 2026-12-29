"""Exercise the bundled cache and preview workers, including damaged objects.

python3 tests/graph_cache_check.py path/to/Aperture [--compare previous] [--project-cli path/to/aperture-cli]
Both executables run on the same deterministic input with separate caches.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
from zipfile import ZipFile

from graph_worker_bench import fan_out, write_frame


BRANCHES = Path(__file__).resolve().parents[1] / 'examples' / 'Aperture-Branches.aproj'


def nested_branches(graph, language='ru'):
    english = language == 'en'
    graph.update(title='Three branches' if english else 'Три ветки', selected=10, subgraphs=[
        dict(id=1, title='RGB channels' if english else 'Сборка RGB', members=[4, 5], collapsed=True),
        dict(id=2, title='Stars and sky' if english else 'Звёзды и фон', members=[8, 9, 10], collapsed=True),
        dict(id=3, title='Processing' if english else 'Обработка',
             members=[6, 7, 8, 9, 10, 11, 12], collapsed=False),
    ])


def check_archive(cli, folder, save_example):
    # Keep source names relative and exercise the actual portable project reader.
    demo = folder / 'Aperture-Subgraphs.aproj'
    with ZipFile(BRANCHES) as source, ZipFile(demo, 'x') as archive:
        project = json.loads(source.read('project.json'))
        project['title'] = 'RGB'
        graph = project['graphs'][0]
        nested_branches(graph)
        for node in graph['nodes']:
            if node['kind'] == 'source':
                name = node['path']
                if Path(name).name != name:
                    raise ValueError('Expected a local archive member')
                archive.writestr(name, source.read(name))
        archive.writestr('project.json', json.dumps(project, ensure_ascii=False, separators=(',', ':')))
    home = folder / 'portable-home'
    home.mkdir()
    env = dict(os.environ, APERTURE_HOME=str(home), APERTURE_NODE_DIR=str(home / 'nodes'),
               YASIP_PLUGIN_DIR=str(home / 'plugins'))
    for path in (BRANCHES, demo):
        subprocess.run([cli, 'graph', 'validate', path], env=env, check=True, stdout=subprocess.PIPE, timeout=30)
    # The RGB result, histogram, both star outputs and denoised branch
    # must all be byte-identical even with independent cold caches.
    for node in (5, 7, 9, 10, 12):
        outputs = []
        for path in (BRANCHES, demo):
            target = folder / f'{path.stem}-{node}.fits'
            subprocess.run([cli, 'graph', 'run', path, target, f'--node={node}'], env=env,
                           check=True, stdout=subprocess.PIPE, timeout=90)
            outputs.append(target.read_bytes())
        if not outputs[0] or outputs[0] != outputs[1]:
            raise ValueError(f'Different packed project output for image {node}')
    if save_example is not None:
        with save_example.open('xb') as output:
            output.write(demo.read_bytes())
    print('Nested portable project and 5 identical FITS outputs passed')


def branch_graph(folder):
    with ZipFile(BRANCHES) as archive:
        graph = json.loads(archive.read('project.json'))['graphs'][0]
        for node in graph['nodes']:
            if node['kind'] == 'source':
                path = folder / Path(node['path']).name
                path.write_bytes(archive.read(node['path']))
                node['path'] = str(path)
    previews = [
        ('mask', 9, dict(mask=True)),
        ('background', 10, {}),
        ('rgb', 5, dict(detail=True)),
        ('draft', 5, dict(draft=next(n for n in graph['nodes'] if n['id'] == 6))),
    ]
    return graph, previews


def float_graph(folder):
    field = folder / 'Кадр.fits'
    write_frame(field, 1537, 811)
    # Negative zero, NaN with payload, infinities, subnormal and finite values.
    with field.open('r+b') as fh:
        fh.seek(2880)
        fh.write(struct.pack('>8I', 0x80000000, 0x7fc90123, 0xff800000, 0x7f800000,
                             0x3f800000, 1, 0xbf000000, 0x40400000))
    return fan_out(field, 3), [('reduced', 1, {}), ('detail', 1, dict(detail=True))]


def stack_graph(folder, width=384, height=256):
    # Uneven noise on the left, a bright signal on the right. Connect the
    # inputs in scrambled order with two empty ports between the first pair.
    nodes = []
    for i in range(3):
        path = folder / f'stack-{i}.fits'
        write_frame(path, width, height)
        noise = (i + 1) / 128
        # A two-pixel pattern would average to zero noise in a half-size preview.
        row = b''.join(struct.pack('>f', 0.125 + noise * ((x * 73 % 127) / 63 - 1))
                       for x in range(width // 2))
        row += struct.pack('>f', 0.6 + 0.02 * i) * (width // 2)
        with path.open('r+b') as frame:
            frame.seek(2880)
            for _ in range(height):
                frame.write(row)
        nodes.append(dict(id=i + 1, kind='source', title='Field', settings={}, path=str(path), frame=0))
    stack = dict(id=4, kind='snr', title='Stack', slots=8, settings=dict(snr=dict(align=False, reference=1)))
    nodes.extend([stack, dict(id=5, kind='image', title='Result', settings={})])
    edges = [{'from': i, 'to': 4, 'port': port} for i, port in [(2, 'F7'), (1, 'F2'), (3, 'F5')]]
    edges.append({'from': 4, 'to': 5, 'port': 'image'})
    graph = dict(title='Stack', selected=4, nodes=nodes, edges=edges)
    return graph, [('stack', 5, {}), ('stack-draft', 1, dict(draft=stack, inputs=[1, 3, 2]))]


def exercise(exe, folder, graph, previews, *, check_groups=True):
    folder.mkdir()
    home = str(folder)
    env = dict(os.environ, APERTURE_HOME=home, HOME=home, TMPDIR=home + os.sep, TEMP=home, TMP=home)
    prefs = dict(backend=1, disk=False, threads=3, memoryGB=3)
    cache = folder / 'cache'
    expected = {(n['id'], 0) for n in graph['nodes']}
    expected.update((n['id'], 1) for n in graph['nodes'] if n['kind'] == 'remove-stars')

    def worker(mode, request, *paths, fail=False):
        src = folder / 'input.json'
        src.write_text(json.dumps(request), encoding='utf-8')
        result = subprocess.run([exe, '--aperture-graph-' + mode, src, *paths],
                                cwd=folder, env=env, capture_output=True, timeout=120)
        if (result.returncode == 0) == fail:
            raise ValueError(f'{mode} returned {result.returncode}: {result.stderr[:500].decode("utf-8", "replace")}')

    def evaluate(label):
        progress = folder / (label + '.json')
        worker('worker', dict(graph=graph, prefs=prefs, target=0), cache, progress)
        report = json.loads(progress.read_text(encoding='utf-8'))
        if not report['complete'] or report['failed'] or report['finished'] != len(expected):
            raise ValueError(f'Incomplete graph on {label}')
        if label in ('warm', 'collapsed', 'expanded') and report['reused'] != len(expected):
            raise ValueError(f'Missing {label} cache entries')
        found = {}
        for row in report['results']:
            item = row['artifact']
            path = Path(item['path'])
            if cache not in path.resolve(strict=True).parents or path.is_symlink():
                raise ValueError('Object outside the isolated cache')
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            if item['sha256'] != digest or item['bytes'] != path.stat().st_size:
                raise ValueError('Incorrect artifact description')
            found[row['id'], row['lane']] = item
        if found.keys() != expected or len(found) != len(report['results']):
            raise ValueError('Missing or duplicate output')
        return {key: value['sha256'] for key, value in found.items()}, found

    initial, objects = evaluate('cold')
    if evaluate('warm')[0] != initial:
        raise ValueError('Cached results differ from first run')
    if check_groups:
        members = [node['id'] for node in graph['nodes']]
        group = dict(id=1, title='Звёзды и фон', members=members, collapsed=True)
        graph = dict(graph, subgraphs=[group])
        if evaluate('collapsed')[0] != initial:
            raise ValueError('Collapsing a subgraph changed an artifact')
        group.update(title='Stars and background', collapsed=False)
        if evaluate('expanded')[0] != initial:
            raise ValueError('Expanding a subgraph changed an artifact')
    images = {}
    for name, num, options in previews:
        meta, pixels = folder / (name + '.json'), folder / (name + '.rgba')
        request = dict(item=objects[num, 0], mask=False, prefs=prefs)
        request.update(options)
        if 'inputs' in request:
            request['inputs'] = [objects[i, 0] for i in request['inputs']]
        worker('preview', request, meta, pixels)
        info = json.loads(meta.read_text(encoding='utf-8'))
        if pixels.stat().st_size != info['width'] * info['height'] * 4:
            raise ValueError(f'Incomplete preview {name}')
        images[name] = (info, hashlib.sha256(pixels.read_bytes()).hexdigest())

    # The last byte may only be FITS padding. It still belongs to the digest.
    item = objects[previews[0][1], 0]
    path = Path(item['path'])
    with path.open('r+b') as fh:
        fh.seek(-1, 2)
        byte = fh.read(1)[0]
        fh.seek(-1, 2)
        fh.write(bytes([byte ^ 1]))
    invalid = folder / 'invalid.rgba'
    worker('preview', dict(item=item, mask=False, prefs=prefs), folder / 'invalid.json', invalid, fail=True)
    if invalid.exists() or evaluate('repair')[0] != initial:
        raise ValueError('Corrupt object was used or could not be repaired')
    return initial, images


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('executable', type=Path)
    parser.add_argument('--compare', type=Path)
    parser.add_argument('--project-cli', type=Path, help='Check a packed project using the standalone CLI')
    parser.add_argument('--save-example', type=Path, help='Save the verified .aproj to a new file')
    args = parser.parse_args()
    if args.save_example and not args.project_cli:
        parser.error('--save-example requires --project-cli')
    with tempfile.TemporaryDirectory(prefix='aperture-check-') as tmp:
        folder = Path(tmp).resolve()
        if args.project_cli:
            check_archive(args.project_cli.resolve(strict=True), folder, args.save_example)
        for label, prepare in [('branches', branch_graph), ('float32', float_graph), ('snr', stack_graph)]:
            graph, previews = prepare(folder)
            result = exercise(args.executable.resolve(strict=True), folder / label, graph, previews)
            if args.compare:
                control = exercise(args.compare.resolve(strict=True), folder / (label + '-ref'), graph, previews,
                                   check_groups=False)
                if control != result:
                    raise ValueError(f'Different outputs or preview data for {label}')
            print(label, len(result[0]), 'outputs,', len(result[1]), 'previews and cache recovery passed')


if __name__ == '__main__':
    main()
