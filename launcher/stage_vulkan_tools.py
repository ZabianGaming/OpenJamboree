"""Stage the pinned Windows SPIRV-Tools binaries and license for a release package."""

import hashlib
import io
from pathlib import Path
import sys
import tarfile
import tempfile
from urllib.request import urlretrieve
import zipfile
from compression import zstd

PACKAGE = 'spirv-tools-2026.4-h49e36cd_2.conda'
URL = f'https://conda.anaconda.org/conda-forge/win-64/{PACKAGE}'
SHA256 = '933e40fe9ca887a63ef742260f0ed801cda317354806504d864764a4ed9749e1'
BINARIES = ('spirv-opt.exe', 'spirv-val.exe', 'SPIRV-Tools.dll', 'SPIRV-Tools-opt.dll')


def verified(path):
    return path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == SHA256


def package_path():
    path = Path(tempfile.gettempdir()) / PACKAGE
    if not verified(path):
        with tempfile.TemporaryDirectory(prefix='oj-spirv-') as temp:
            download = Path(temp) / PACKAGE
            urlretrieve(URL, download)
            if not verified(download):
                raise ValueError('SPIRV-Tools download failed checksum verification')
            download.replace(path)
    return path


def read_archive(package, prefix):
    entries = [name for name in package.namelist() if name.startswith(prefix) and name.endswith('.tar.zst')]
    if len(entries) != 1:
        raise ValueError(f'expected one {prefix} archive in SPIRV-Tools package')
    return tarfile.open(fileobj=io.BytesIO(zstd.decompress(package.read(entries[0]))))


def stage(destination):
    destination.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(package_path()) as package:
        with read_archive(package, 'pkg-') as binaries:
            for name in BINARIES:
                with binaries.extractfile(f'Library/bin/{name}') as source:
                    (destination / name).write_bytes(source.read())
        with read_archive(package, 'info-') as info:
            with info.extractfile('info/licenses/LICENSE') as source:
                (destination / 'LICENSE-SPIRV-Tools.txt').write_bytes(source.read())


if __name__ == '__main__':
    stage(Path(sys.argv[1]))
