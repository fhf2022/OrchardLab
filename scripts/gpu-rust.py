# SPDX-License-Identifier: GPL-3.0-or-later
"""Private, minimal GNU-hosted Rust toolchain for the Harmony GPU build."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import tarfile
import tempfile


BASE = Path(__file__).resolve().parents[1]
ROOT = BASE / 'out/tools/rust'
DIST = 'https://static.rust-lang.org/dist/2026-12-24/'
HOST = 'x86_64-pc-windows-gnu'
TARGET = 'aarch64-unknown-linux-ohos'
COMPONENTS = [
    ('rustc', HOST, 'c6014908d7ac053a3255c2dc84b2e5ca610f025e2e2fde61ee355d207847a790'),
    ('cargo', HOST, 'df31a4240697a3b3adb281080b880a2077d35de599e3f8810130a07efcae01e3'),
    ('rust-mingw', HOST, 'e7c3d3faa0fe5a80b1b8014e9b27ec1a91af83793c10e0320833164939bd989a'),
    ('rust-std', HOST, '5ea6ae34ad54afa4a0c1a754777b1158672b4dba4e6f903f50c8e4d4616b306d'),
    ('rust-std', TARGET, '432833ba98a6d5e57d8e30332756363cbfa4dec64922aeb5b3f2cc73f2a72915'),
]


def install(component):
    name, target, checksum = component
    pkg = f'{name}-1.101.0-{target}'
    stamp = ROOT / ('.' + pkg)
    if stamp.exists() and stamp.read_text() == checksum:
        return
    with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
        archive = Path(tmp) / (pkg + '.tar.xz')
        subprocess.run(['curl.exe', '-fsSL', '--retry', '2', '--connect-timeout', '15',
                        '--max-time', '420', '-o', archive, DIST + archive.name], check=True)
        sha = hashlib.sha256()
        with archive.open('rb') as src:
            for chunk in iter(lambda: src.read(1 << 20), b''):
                sha.update(chunk)
        if sha.hexdigest() != checksum:
            raise ValueError(f'official Rust checksum mismatch for {pkg}')
        with tarfile.open(archive, 'r|xz') as tar:
            count = 0
            for member in tar:
                parts = PurePosixPath(member.name).parts
                if not member.isfile() or len(parts) < 4 or parts[2] not in ('bin', 'lib', 'libexec'):
                    continue
                if parts[0] != pkg or '..' in parts or ':' in member.name or '\\' in member.name:
                    raise ValueError('unexpected Rust archive layout')
                dest = ROOT.joinpath(*parts[2:])
                if ROOT.resolve() not in dest.resolve().parents:
                    raise ValueError('unexpected tool path')
                dest.parent.mkdir(parents=True, exist_ok=True)
                with tar.extractfile(member) as src, dest.open('wb') as out:
                    shutil.copyfileobj(src, out)
                count += 1
        if not count:
            raise ValueError(f'empty toolchain package: {pkg}')
        stamp.write_text(checksum)
        print(f'{pkg}: {count} files', flush=True)


if __name__ == '__main__':
    ROOT.mkdir(exist_ok=True, parents=True)
    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(install, COMPONENTS))
    for tool in ['rustc', 'cargo']:
        subprocess.run([ROOT / 'bin' / (tool + '.exe'), '--version'], check=True)
