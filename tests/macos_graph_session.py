"""Opt-in Mac UI integration test. Pass a locally built Aperture.app.

Build a probe in a temporary clone and only drive that app's own window.
The user's actual clipboard, preferences, documents and input stay untouched.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from graph_worker_bench import write_frame

ROOT = Path(__file__).resolve().parents[1]


def build_probe(bundle, folder):
    clone = folder / 'Aperture.app'
    try:
        subprocess.run(['cp', '-cR', str(bundle), str(clone)], check=True)
    except subprocess.CalledProcessError:
        shutil.copytree(bundle, clone, dirs_exist_ok=True, symlinks=True)
    mac = clone / 'Contents/MacOS'
    with (folder / 'aperture-shader.h').open('wb') as output:
        subprocess.run(['xxd', '-i', '-n', 'aperture_shader', 'src/native/pixels.hlsl'],
                       cwd=ROOT, stdout=output, check=True)
    native = 'libaperture_native.dylib'
    subprocess.run(['xcrun', 'clang', '-I', str(folder), '-O2', '-dynamiclib',
                    '-install_name', '@rpath/' + native, '-framework', 'AppKit',
                    '-framework', 'ImageIO', '-framework', 'CoreGraphics',
                    '-framework', 'Metal', '-fobjc-arc', '-fblocks', '-ffp-contract=off',
                    'tests/macos_graph_session.m', 'src/native/posix-fits.c', '-o', str(folder / native)],
                   cwd=ROOT, check=True)
    os.replace(folder / native, mac / native)
    subprocess.run(['codesign', '--force', '--deep', '--sign', '-', str(clone)], check=True)
    return mac


def exercise(bundle, folder, screenshots, branches=None):
    mac = build_probe(bundle, folder)
    home = folder / 'home'
    home.mkdir()
    originals = {}
    for i, name in enumerate(['field.fits', 'Луна 50%25.fits', 'Blue+star.fits']):
        path = folder / name
        write_frame(path, 168 + 12 * i, 120)
        originals[path] = hashlib.sha256(path.read_bytes()).hexdigest()
    source = dict(id=1, title='Field', kind='source', path=str(folder / 'field.fits'), channels=1, frame=0,
                  x=0, y=0, settings={})
    hist = dict(id=2, title='Hist', kind='stretch', x=255, y=0, settings={})
    photo = dict(id=3, title='Hist', kind='image', x=510, y=0, settings={})
    graph = dict(title='Graph', selected=3, nodes=[source, hist, photo],
                 edges=[{'from': 1, 'to': 2}, {'from': 2, 'to': 3}])
    title = 'Selection'
    if branches:
        from graph_cache_check import branch_graph
        graph, _ = branch_graph(folder)
        english = branches == 'en'
        (home / 'preferences.json').write_text(json.dumps(dict(language=branches)), encoding='utf8')
        for item in graph['nodes']:
            if item['kind'] == 'source':
                path = Path(item['path'])
                originals[path] = hashlib.sha256(path.read_bytes()).hexdigest()
        title = 'RGB'
        graph.update(title='Three branches' if english else 'Три ветки', selected=10, subgraphs=[
            dict(id=1, title='RGB channels' if english else 'Сборка RGB', members=[4, 5], collapsed=True),
            dict(id=2, title='Stars and sky' if english else 'Звёзды и фон', members=[8, 9, 10], collapsed=True),
            dict(id=3, title='Processing' if english else 'Обработка',
                 members=[6, 7, 8, 9, 10, 11, 12], collapsed=False),
        ])
    project = folder / 'session.aperture-project'
    project.write_text(json.dumps(dict(version=2, title=title, graphs=[graph])), encoding='utf8')
    env = dict(os.environ, APERTURE_TRANSFER_FIXTURE=str(folder), APERTURE_HOME=str(home),
               APERTURE_NODE_DIR=str(home / 'nodes'), YASIP_PLUGIN_DIR=str(home / 'plugins'),
               TEYRA_UI_LIBRARY=str(mac / 'libteyra_ui_native.dylib'),
               YASIP_CFITSIO_LIBRARY=str(mac / 'libcfitsio.dylib'))
    if branches:
        env['APERTURE_TEST_GROUPS'] = branches
    log = folder / 'session.log'
    try:
        with log.open('w') as stream:
            result = subprocess.run([str(mac / 'Aperture'), str(project)], cwd=folder, env=env,
                                    stdout=stream, stderr=stream, timeout=95, text=True)
    finally:
        trace = log.read_text(errors='replace')
        print(trace[-1800:])
        if screenshots:
            screenshots.mkdir(parents=True, exist_ok=True)
            for shot in folder.glob('step-*.png'):
                shutil.copyfile(shot, screenshots / shot.name)
    result.check_returncode()
    assert 'PROBE PASS' in trace, 'the native window did not finish all steps'
    final = json.loads(project.read_text(encoding='utf8'))['graphs'][0]
    if branches:
        assert len(final['nodes']) == 12
        assert [(g['id'], g['members'], g['collapsed']) for g in final['subgraphs']] == [
            (g['id'], g['members'], g['collapsed']) for g in graph['subgraphs']]
        assert all(hashlib.sha256(path.read_bytes()).hexdigest() == digest for path, digest in originals.items())
        print('Nested groups, selected hidden image, resizing, saved layout and original sources OK')
        return
    assert len(final['nodes']) == len({node['id'] for node in final['nodes']}) == 6
    assert not final.get('subgraphs')
    assert sorted((e['from'], e['to']) for e in final['edges']) == [(1, 2), (2, 3)]
    assert all(hashlib.sha256(path.read_bytes()).hexdigest() == digest for path, digest in originals.items())
    print('Window, keyboard, subgraphs, clipboard, drop, persisted links and untouched originals OK')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('--screenshots', type=Path)
    parser.add_argument('--branches', choices=['ru', 'en'], help='Check a saved nested RGB layout across window sizes')
    options = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='aperture-graph-ui-') as directory:
        exercise(options.bundle.resolve(strict=True), Path(directory).resolve(), options.screenshots, options.branches)
