"""Publish only a complete, previously tested set of GitHub release assets."""
from pathlib import Path
from version import version
import hashlib
import json
import os
import re
import subprocess
import sys
import time

def gh(*args):
    return subprocess.check_output(['gh', *args], text=True).strip()

def releases(repo):
    pages = json.loads(gh('api', '--paginate', '--slurp', 'repos/'+repo+'/releases?per_page=100'))
    return [item for page in pages for item in page]

def numbered(tag):
    if not re.fullmatch(r'v\d+\.\d+\.\d+', tag):
        return ()
    return tuple(int(v) for v in tag[1:].split('.'))

def check_version(tag, published):
    for entry in published:
        if entry['tag_name'] == tag:
            raise ValueError('Release or draft already exists for '+tag)
        if not entry['draft'] and not entry['prerelease'] and numbered(entry['tag_name']) >= numbered(tag):
            raise ValueError('Refusing to replace a newer or equal stable release')

def checksums(folder):
    names = [f'Aperture-{version}-{target}.zip' for target in
             ['Linux-x64', 'Windows-x64', 'macOS-arm64', 'source']]
    if {p.name for p in folder.iterdir()} != set(names+['SHA256SUMS']):
        raise ValueError('Release artifact must contain exactly four archives and SHA256SUMS')
    hashes = {}
    for name in names+['SHA256SUMS']:
        file = folder/name
        if not file.is_file() or file.is_symlink() or not file.stat().st_size:
            raise ValueError('Missing '+name)
        hashes[name] = hashlib.sha256(file.read_bytes()).hexdigest()
    if (folder/'SHA256SUMS').read_text() != ''.join(hashes[n]+'  '+n+'\n' for n in sorted(names)):
        raise ValueError('Mismatched build checksums')
    return hashes

def commit_version(folder, repo, sha):
    # The release tag, source archive and checked binaries must describe one tree.
    from release import sources, root
    import zipfile

    branch = os.environ['GITHUB_REF_NAME']
    head = gh('api', f'repos/{repo}/git/ref/heads/{branch}', '--jq', '.object.sha')
    if head != sha or subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip() != sha:
        raise ValueError('Branch changed during the build. Run Release again from the latest commit.')
    with zipfile.ZipFile(folder/f'Aperture-{version}-source.zip') as archive:
        files = list(sources())
        if len(files) != len(archive.infolist()):
            raise ValueError('Release source tree differs from checkout')
        for path in files:
            entry = f'Aperture-{version}/' + path.relative_to(root).as_posix()
            if archive.read(entry) != path.read_bytes():
                raise ValueError('Source mismatch for ' + entry)
    paths = ['project.json', 'macos/Info.plist', 'windows/app.rc', 'windows/README.txt',
             'src/aperture/version.te']
    if not subprocess.check_output(['git', 'diff', '--name-only', 'HEAD', '--', *paths]):
        return sha
    subprocess.run(['git', '-c', 'user.name=github-actions[bot]', '-c',
                    'user.email=41898282+github-actions[bot]@users.noreply.github.com',
                    'commit', '-m', 'Release Aperture ' + version, '--', *paths], check=True)
    subprocess.run(['git', '-c', 'credential.helper=', '-c',
                    'credential.https://github.com.helper=!gh auth git-credential',
                    'push', 'origin', 'HEAD:refs/heads/' + branch], check=True)
    return subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip()


def main(folder, update_branch=False):
    repo = os.environ['GH_REPO']
    sha = os.environ['GITHUB_SHA']
    tag = 'v'+version
    if os.environ.get('GITHUB_EVENT_NAME') != 'workflow_dispatch':
        raise ValueError('Use the manual release workflow')
    hashes = checksums(folder)
    check_version(tag, releases(repo))
    tags = json.loads(gh('api', f'repos/{repo}/git/matching-refs/tags/{tag}'))
    if any(t['ref'] == 'refs/tags/'+tag for t in tags):
        raise ValueError('Tag already exists for '+tag)
    if update_branch:
        sha = commit_version(folder, repo, sha)
    print(gh('release','create',tag,'--target',sha,'--draft','--generate-notes',
             '--title','Aperture '+version, *[str(folder/name) for name in hashes]))
    for _ in range(12):
        drafts = [r for r in releases(repo) if r['tag_name']==tag and r['target_commitish']==sha
                  and r['draft'] and not r['prerelease']]
        if len(drafts)==1:
            files = drafts[0]['assets']
            if len(files)==len(hashes) and {a['name'] for a in files} == set(hashes) and all(
                a['state']=='uploaded' and a.get('digest')=='sha256:'+hashes[a['name']] and
                a['size']==(folder/a['name']).stat().st_size for a in files):
                print(gh('release','edit',tag,'--draft=false','--latest'))
                return
        time.sleep(5)
    raise ValueError('GitHub could not verify every asset. The release was left as a draft.')

if __name__ == '__main__':
    main(Path(sys.argv[1]).resolve(), update_branch=True)
