"""Build tiny inert upgrade fixtures. Never put these in a release directory."""
from pathlib import Path
from tempfile import TemporaryDirectory
import shutil
import sys
import zipfile

from installers import make_msi, make_setup, run


def build(archive, output):
    output.mkdir(parents=True, exist_ok=False)
    with zipfile.ZipFile(archive) as z:
        icon = z.read('Aperture/Resources/aperture.ico')
    for number in ('0.0.1', '0.0.2'):
        with TemporaryDirectory(dir=output) as tmp:
            work = Path(tmp)
            app = work / 'Aperture'
            resources = app / 'Resources'
            resources.mkdir(parents=True)
            (resources / 'aperture.ico').write_bytes(icon)
            (resources / 'Installation').write_bytes(b'msi\n')
            (resources / 'Aperture.version').write_text(number + '\n', encoding='ascii')
            # Never executed. Distinct bytes make a failed rollback observable.
            for item in ('Aperture.exe', 'aperture-cli.exe', 'aperture-update.exe', 'teyra_ui_native.dll'):
                (app / item).write_text(item + ' ' + number, encoding='ascii')
            make_msi(app, number, work)
            msi = work / 'Aperture.msi'
            if number == '0.0.1':
                msi.replace(output / 'baseline.msi')
                continue
            shutil.copyfile(msi, output / 'retry.msi')
            # Only the test MSI executes the file operations early. Force a
            # real rollback after writing the new files and before committing.
            sequence = 'INSERT INTO `InstallExecuteSequence` (`Action`, `Condition`, `Sequence`) VALUES '
            run('msibuild', msi, '-q',
                "INSERT INTO `CustomAction` (`Action`, `Type`, `Target`) "
                "VALUES ('ApertureTestFailure', 19, 'Intentional upgrade failure')",
                '-q', sequence + "('InstallExecute', 'WIX_UPGRADE_DETECTED', 6501)",
                '-q', sequence + "('ApertureTestFailure', 'WIX_UPGRADE_DETECTED', 6502)")
            make_setup(app, number, work)
            (work / 'Aperture-x64.exe').replace(output / 'failure.exe')
            msi.replace(output / 'failure.msi')


if __name__ == '__main__':
    build(Path(sys.argv[1]), Path(sys.argv[2]))
