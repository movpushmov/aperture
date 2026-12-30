"""Build native installers from the exact portable ZIPs shipped in the release."""
from pathlib import Path, PurePosixPath
from tempfile import TemporaryDirectory
import hashlib
import os
import shutil
import subprocess
import sys
import uuid
import xml.etree.ElementTree as ET
import zipfile

from distribution import check_installer, installers, targets
from version import root, version

# Stable across releases. Different physical file paths get different component IDs.
upgrade = uuid.UUID('4310fd4a-c83e-43af-98be-31bd2782a003')
dist = root / 'dist'


def run(*args, cwd=None):
    subprocess.run(args, cwd=cwd, check=True)


def unpack(archive, destination, top):
    seen = set()
    with zipfile.ZipFile(archive) as z:
        for info in z.infolist():
            path = PurePosixPath(info.filename)
            key = info.filename.casefold()
            if (len(path.parts) < 2 or path.parts[0] != top or '..' in path.parts or
                    path.as_posix() != info.filename or '\\' in info.filename or ':' in info.filename or
                    key in seen or (info.external_attr >> 16) & 0o170000 != 0o100000):
                raise ValueError('Invalid ZIP member: ' + info.filename)
            seen.add(key)
            target = Path(z.extract(info, destination))
            target.chmod(0o755 if (info.external_attr >> 16) & 0o111 else 0o644)
    return destination / top


def macos(archive, work):
    payload = work / 'volume'
    app = unpack(archive, payload, 'Aperture.app')
    if (app / 'Contents/Resources/Aperture.version').read_text().strip() != version:
        raise ValueError('Unexpected macOS version')
    run('codesign', '--verify', '--deep', '--strict', app)
    (payload / 'Applications').symlink_to('/Applications')
    image = work / 'install.dmg'
    run('hdiutil', 'create', '-quiet', '-fs', 'HFS+', '-volname', 'Aperture',
        '-srcfolder', payload, '-format', 'UDZO', image)
    run('hdiutil', 'verify', '-quiet', image)
    mount = work / 'mounted'
    mount.mkdir()
    run('hdiutil', 'attach', '-readonly', '-nobrowse', '-noautoopen', '-mountpoint', mount, image)
    try:
        run('codesign', '--verify', '--deep', '--strict', mount / 'Aperture.app')
        if os.readlink(mount / 'Applications') != '/Applications':
            raise ValueError('Missing Applications shortcut')
    finally:
        run('hdiutil', 'detach', mount)
    return {'dmg': image}


def desktop(archive, work, extension):
    app = unpack(archive, work, 'Aperture')
    resources = app / 'Resources'
    if (resources / 'Aperture.version').read_text().strip() != version:
        raise ValueError('Mismatched installer version')
    with (resources / 'Installation').open('x', encoding='ascii') as marker:
        marker.write(extension + '\n')
    return app


def linux(archive, work):
    app = desktop(archive, work, 'deb')
    package = work / 'package'
    for directory in ('DEBIAN', 'opt', 'usr/bin', 'usr/share/applications',
                      'usr/share/icons/hicolor/scalable/apps', 'usr/share/doc/aperture'):
        (package / directory).mkdir(parents=True)
    size = sum((p.stat().st_size + 1023) // 1024 for p in app.rglob('*') if p.is_file())
    (package / 'DEBIAN/control').write_text(f"""Package: aperture
Version: {version}
Architecture: amd64
Section: science
Priority: optional
Maintainer: Aperture contributors <49155506+movpushmov@users.noreply.github.com>
Installed-Size: {size}
Homepage: https://github.com/movpushmov/aperture
Depends: ca-certificates, libc6, libstdc++6, libgcc-s1, zenity, libsdl3-0, libcurl4t64, libpangocairo-1.0-0, libgssapi-krb5-2, xdg-utils
Description: Graph-based astrophotography editor
 Process FITS and XISF images in Float32, compare branches of a graph and
 create custom WebAssembly processing nodes with the included Teyra SDK.
""", encoding='utf-8')
    app.rename(package / 'opt/aperture')
    for link, binary in [('aperture', 'Aperture'), ('aperture-cli', 'aperture-cli'),
                         ('aperture-mcp', 'Resources/aperture-mcp')]:
        (package / 'usr/bin' / link).symlink_to('../../opt/aperture/' + binary)
    shutil.copyfile(root / '.github/assets/aperture.svg',
                    package / 'usr/share/icons/hicolor/scalable/apps/aperture.svg')
    shutil.copyfile(root / 'linux/aperture.desktop', package / 'usr/share/applications/aperture.desktop')
    shutil.copyfile(root / 'LICENSE', package / 'usr/share/doc/aperture/copyright')
    output = work / 'install.deb'
    run('dpkg-deb', '--root-owner-group', '-Zxz', '-z4', '--build', package, output)
    run('dpkg-deb', '--info', output)
    return {'deb': output}


def product_code(number):
    return str(uuid.uuid5(upgrade, 'version/' + number))


def make_wxs(app, number):
    major, minor, build = map(int, number.split('.'))
    if not (0 <= major <= 255 and 0 <= minor <= 255 and 0 <= build <= 65535):
        raise ValueError('Windows Installer supports versions up to 255.255.65535')
    add = ET.SubElement
    document = ET.Element('Wix', xmlns='http://schemas.microsoft.com/wix/2006/wi')
    product = add(document, 'Product', Id=product_code(number),
                  UpgradeCode=str(upgrade), Name='Aperture', Version=number,
                  Language='1033', Manufacturer='Aperture Contributors')
    add(product, 'Package', InstallerVersion='500', Compressed='yes', InstallScope='perMachine')
    add(product, 'MajorUpgrade', DowngradeErrorMessage='A newer version of Aperture is already installed.')
    # All components are private to Aperture. Refresh the entire payload,
    # including binaries for which wixl emits no File.Version value.
    add(product, 'Property', Id='REINSTALLMODE', Value='amus')
    add(product, 'Property', Id='MsiLogging', Value='voicewarmupx')
    add(product, 'Condition', Message='Enable Windows Installer rollback before upgrading Aperture.').text = (
        'NOT WIX_UPGRADE_DETECTED OR NOT (RollbackDisabled OR DISABLEROLLBACK)')
    add(product, 'Binary', Id='ApertureRecovery', SourceFile='recovery.dll')
    add(product, 'Media', Id='1', Cabinet='aperture.cab', EmbedCab='yes')
    add(product, 'Icon', Id='Aperture.ico', SourceFile='Aperture/Resources/aperture.ico')
    add(product, 'Property', Id='ARPPRODUCTICON', Value='Aperture.ico')
    add(product, 'Property', Id='ARPURLINFOABOUT', Value='https://github.com/movpushmov/aperture')
    feature = add(product, 'Feature', Id='Editor', Title='Aperture', Level='1')
    target = add(product, 'Directory', Id='TARGETDIR', Name='SourceDir')
    add(target, 'Directory', Id='ProgramMenuFolder')
    programs = add(target, 'Directory', Id='ProgramFiles64Folder')
    install = add(programs, 'Directory', Id='INSTALLDIR', Name='Aperture')
    directories = {Path('.'): install}
    for path in sorted(app.rglob('*')):
        rel = path.relative_to(app)
        parent = directories[rel.parent]
        key = uuid.uuid5(upgrade, 'file/' + rel.as_posix().casefold())
        if path.is_dir():
            directories[rel] = add(parent, 'Directory', Id='D' + key.hex, Name=path.name)
            continue
        component = add(parent, 'Component', Id='C' + key.hex, Guid=str(key), Win64='yes')
        add(component, 'File', Id='F' + key.hex, Name=path.name,
            KeyPath='yes', Source='Aperture/' + rel.as_posix())
        if rel.as_posix() == 'Aperture.exe':
            add(component, 'Shortcut', Id='StartAperture', Directory='ProgramMenuFolder',
                Name='Aperture', Target='[INSTALLDIR]Aperture.exe',
                WorkingDirectory='INSTALLDIR', Icon='Aperture.ico')
        add(feature, 'ComponentRef', Id=component.attrib['Id'])
    return ET.ElementTree(document)


def digest(path):
    checksum = hashlib.sha256()
    with path.open('rb') as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b''):
            checksum.update(chunk)
    return checksum.digest()


# wixl hard-codes MajorUpgrade immediately *before* InstallInitialize, so
# failure during installation can leave the user without either version.
# Retire the old registration only after committing the new product.
# Stable component IDs let Windows keep every shared file during retirement.
upgrade_condition = 'WIX_UPGRADE_DETECTED AND NOT Installed'
previous_condition = 'NOT Installed AND NOT REMOVE AND NOT WIX_DOWNGRADE_DETECTED'
# Immediate planning passes a transaction ID to the deferred backup and
# its corresponding rollback and commit actions. No paths come from MSI
# properties, the command line or the installed filesystem.
recovery_condition = '(WIX_UPGRADE_DETECTED OR (Installed AND REINSTALL)) AND NOT REMOVE'
recovery_actions = (
    ('AperturePlan', 1),                      # DLL
    ('ApertureRestore', 1 + 1024 + 2048 + 256),  # deferred, system, rollback
    ('ApertureBackup', 1 + 1024 + 2048),
    ('ApertureCommit', 1 + 1024 + 2048 + 512),   # deferred, system, commit
)
repair_condition = 'Installed AND NOT REMOVE AND NOT REINSTALL AND NOT ADDLOCAL AND NOT ADDSOURCE AND NOT PATCH'


def msi_rows(package, table):
    rows = subprocess.check_output(['msiinfo', 'export', package, table], text=True).splitlines()
    return [line.split('\t') for line in rows[3:]]


def check_transaction(rows):
    actions = {action: (condition, int(seq)) for action, condition, seq in rows}
    order = ('FindRelatedProducts', 'AperturePrevious', 'LaunchConditions', 'CostInitialize',
             'CostFinalize', 'ApertureMenu', 'InstallValidate', 'InstallInitialize', *(a for a, _ in recovery_actions), 'ProcessComponents', 'InstallFiles', 'CreateShortcuts',
             'RegisterProduct', 'PublishProduct', 'InstallFinalize', 'RemoveExistingProducts')
    if not all(actions[a][1] < actions[b][1] for a, b in zip(order, order[1:])):
        raise ValueError('Unsafe Windows Installer upgrade sequence')
    if actions['AperturePrevious'][0] != previous_condition:
        raise ValueError('Unsafe previous product detection')
    if actions['ApertureMenu'][0] != 'ALLUSERS':
        raise ValueError('Start menu location must match the installation scope')
    if actions['RemoveExistingProducts'][0] != upgrade_condition:
        raise ValueError('Missing upgrade guard')
    if any(actions[name][0] != recovery_condition for name, _ in recovery_actions):
        raise ValueError('Unsafe Windows Installer backup guard')
    condition, seq = actions['RepairAperture']
    if condition != repair_condition or not 0 < seq < actions['CostInitialize'][1]:
        raise ValueError('Missing same-version repair')


def finalize_msi(package):
    # Use the same database tools as wixl. Check the actual shipping tables,
    # not just the authoring XML (wixl does not honor MajorUpgrade.Schedule).
    sequence = 'INSERT INTO `InstallExecuteSequence` (`Action`, `Condition`, `Sequence`) VALUES '
    queries = [
        f"UPDATE `InstallExecuteSequence` SET `Sequence` = 6700, `Condition` = '{upgrade_condition}' "
        "WHERE `Action` = 'RemoveExistingProducts'",
        "INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) "
        "VALUES ('AperturePrevious', 1, 'ApertureRecovery', 'AperturePrevious')",
        sequence + f"('AperturePrevious', '{previous_condition}', 50)",
        # A second /i of the same package repairs a missing GUI and shortcut,
        # without overriding explicit maintenance choices such as /x.
        "INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) "
        "VALUES ('RepairAperture', 51, 'REINSTALL', 'ALL')",
        sequence + f"('RepairAperture', '{repair_condition}', 799)",
        "INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) "
        "VALUES ('ApertureMenu', 1, 'ApertureRecovery', 'ApertureMenu')",
        sequence + "('ApertureMenu', 'ALLUSERS', 1100)",
    ]
    for seq, (name, kind) in enumerate(recovery_actions, start=1501):
        queries += [
            "INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) "
            f"VALUES ('{name}', {kind}, 'ApertureRecovery', '{name}')",
            sequence + f"('{name}', '{recovery_condition}', {seq})",
        ]
    run('msibuild', package, *(arg for query in queries for arg in ('-q', query)))
    actions = {row[0]: row[1:4] for row in msi_rows(package, 'CustomAction')}
    for name, kind in (('AperturePrevious', 1), ('ApertureMenu', 1), *recovery_actions):
        if actions.get(name) != [str(kind), 'ApertureRecovery', name]:
            raise ValueError(f'Invalid MSI recovery action {name}')
    check_transaction(msi_rows(package, 'InstallExecuteSequence'))


def recovery_paths(app):
    # Only known payload paths may be copied into Program Files during
    # recovery. Do not traverse the user's tree or import untrusted paths.
    files = []
    directories = ['.']
    for entry in sorted(app.rglob('*')):
        rel = entry.relative_to(app)
        name = str(rel).replace('/', '\\')
        if (not name.isascii() or not name.isprintable() or len(name) > 200 or
                any(c in name for c in '"!$<>:?*|') or entry.is_symlink() or
                any(part.endswith((' ', '.')) or '\\' in part for part in rel.parts) or
                not (entry.is_dir() or entry.is_file())):
            raise ValueError('Unsafe installer recovery path')
        (directories if entry.is_dir() else files).append(name)
    return directories, files


def snapshot_list(app):
    directories, files = recovery_paths(app)
    lines = ['; Generated from the verified MSI payload, never from the installed tree.']
    for names, operation in [(directories, 'ProtectDirectory'), (files, 'ProtectFile')]:
        for name in names:
            lines += [f'  StrCpy $4 "{name}"', f'  Call {operation}', '  IfErrors failed']
    return '\n'.join(lines) + '\n'


def previous_codes(number):
    # A rollback can drop the UpgradeCode association of a still installed
    # product. Look up only earlier Aperture product IDs, never scan or edit
    # the installer registry. Cover the legacy MSIs and recent patch releases.
    major, minor, patch = current = tuple(map(int, number.split('.')))
    versions = {(0, 3, 11), (0, 3, 12), (0, 3, 13)}
    versions.update((major, minor, p) for p in range(max(0, patch - 8), patch))
    return ['{' + product_code('.'.join(map(str, v))).upper() + '}'
            for v in sorted(versions) if v < current and (v >= (0, 3, 11) or current < (0, 3, 11))]


def recovery_header(app, number=version):
    folders, files = recovery_paths(app)
    declarations = []
    for key, items in [('directories', folders), ('files', files)]:
        names = ['    L"' + item.replace('\\', '\\\\') + '",' for item in items]
        declarations.append('static const wchar_t *const ' + key + '[] = {\n' +
                            '\n'.join(names) + '\n};\n')
    previous = ['    L"' + code + '",' for code in previous_codes(number)]
    declarations.append('static const wchar_t *const previous[] = {\n' +
                        '\n'.join(previous) + '\n    NULL\n};\n')
    return ''.join(declarations)


def make_msi(app, number, work):
    (work / 'payload.h').write_text(recovery_header(app, number), encoding='ascii')
    run(os.getenv('APERTURE_MINGW_CC', 'x86_64-w64-mingw32-gcc'),
        '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-shared', '-s', '-I.',
        root / 'windows/installer-recovery.c', '-o', 'recovery.dll', '-lmsi', '-lshell32', '-lole32',
        cwd=work)
    make_wxs(app, number).write(work / 'install.wxs', encoding='UTF-8', xml_declaration=True)
    run('wixl', '-a', 'x64', '-o', 'Aperture.msi', 'install.wxs', cwd=work)
    finalize_msi(work / 'Aperture.msi')


def make_setup(app, number, work):
    (work / 'snapshot.nsh').write_text(snapshot_list(app), encoding='ascii')
    shutil.copyfile(root / 'windows/installer.nsi', work / 'installer.nsi')
    shutil.copyfile(root / 'LICENSE', work / 'LICENSE.txt')
    run('makensis', '-V2', '-DVERSION=' + number, 'installer.nsi', cwd=work)


def windows(archive, work):
    app = desktop(archive, work, 'msi')
    make_msi(app, version, work)
    # Check the actual cabinet, including hidden files in the compiler SDK.
    (work / 'check').mkdir()
    subprocess.run(['msiextract', '-C', 'check', 'Aperture.msi'], cwd=work,
                   check=True, stdout=subprocess.DEVNULL)
    installed = list((work / 'check').rglob('Aperture.exe'))
    if len(installed) != 1:
        raise ValueError('Missing MSI application')
    folder = installed[0].parent
    for item in app.rglob('*'):
        if item.is_file() and digest(item) != digest(folder / item.relative_to(app)):
            raise ValueError(f'MSI payload mismatch: {item.name}')
    make_setup(app, version, work)
    return {'msi': work / 'Aperture.msi', 'exe': work / 'Aperture-x64.exe'}


def main(target):
    if target not in targets:
        raise ValueError('Unknown installer target')
    archive = dist / f'Aperture-{version}-{target}.zip'
    with TemporaryDirectory(dir=dist) as tmp:
        work = Path(tmp)
        output = {'macOS-arm64': macos, 'Windows-x64': windows, 'Linux-x64': linux}[target](archive, work)
        names = installers(version, target)
        for name in names:
            check_installer(output[Path(name).suffix[1:]])
        for name in names:
            output[Path(name).suffix[1:]].replace(dist / name)
            print('Verified', name, (dist / name).stat().st_size)


if __name__ == '__main__':
    main(sys.argv[1])
