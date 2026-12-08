"""Fetch pinned C dependencies/build compiler; never needed on the router."""
import hashlib
import os
from pathlib import Path
import shutil
import tarfile
import urllib.request
import zipfile

root = Path(__file__).resolve().parent
cache = Path(os.environ.get('LOCALAPPDATA', str(root))) / 'Temp' / 'mys-c-toolchain'
cache.mkdir(parents=True, exist_ok=True)
packages = [
    ('zig.zip', 'https://ziglang.org/download/0.15.2/zig-x86_64-windows-0.15.2.zip',
     '3a0ed1e8799a2f8ce2a6e6290a9ff22e6906f8227865911fb7ddedc3cc14cb0c'),
    ('mbedtls.tar', 'https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.7/mbedtls-3.6.7.tar.bz2',
     'a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6'),
    ('cjson.tar', 'https://github.com/DaveGamble/cJSON/archive/refs/tags/v1.7.19.tar.gz',
     '7fa616e3046edfa7a28a32d5f9eacfd23f92900fe1f8ccd988c1662f30454562'),
]
for name, url, digest in packages:
    path = cache / name
    if not path.exists():
        print('Downloading', name, flush=True)
        urllib.request.urlretrieve(url, path)
    if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise RuntimeError(f'{name}: SHA-256 mismatch; refusing to use it')
    if name.endswith('.zip'):
        with zipfile.ZipFile(path) as z:
            for member in z.infolist():
                if not (cache / member.filename).resolve().is_relative_to(cache.resolve()):
                    raise RuntimeError('Unsafe ZIP member')
            z.extractall(cache)
    else:
        with tarfile.open(path) as tar:
            members = tar.getmembers()
            for m in members:
                if m.issym() or m.islnk() or not (cache / m.name).resolve().is_relative_to(cache.resolve()):
                    raise RuntimeError('Unsafe tar member')
            tar.extractall(cache, members=members)
vendor = root / 'vendor'
vendor.mkdir(exist_ok=True)
mb = cache / 'mbedtls-3.6.7'
for name in ['include', 'library', '3rdparty']:
    shutil.copytree(mb / name, vendor / 'mbedtls' / name, dirs_exist_ok=True)
for name in ['cJSON.c', 'cJSON.h']:
    shutil.copy2(cache / 'cJSON-1.7.19' / name, vendor / name)
licenses = root / 'dist' / 'licenses'
licenses.mkdir(parents=True, exist_ok=True)
shutil.copy2(mb / 'LICENSE', licenses / 'mbedtls-LICENSE.txt')
shutil.copy2(cache / 'cJSON-1.7.19' / 'LICENSE', licenses / 'cJSON-LICENSE.txt')
shutil.copy2(root / 'LICENSE', licenses / 'miyoushe-LICENSE.txt')
for name in ['LICENSE-MIYOUSHE', 'LICENSE-KURO', 'LICENSE-KURO-LOGIN']:
    if (root / name).exists():
        shutil.copy2(root / name, licenses / (name + '.txt'))
print('Zig:', cache / 'zig-x86_64-windows-0.15.2' / 'zig.exe')
