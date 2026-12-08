"""Build with Zig's C compiler; only the build computer needs Python/Zig."""
import argparse, pathlib, subprocess

p = argparse.ArgumentParser()
p.add_argument('--zig', required=True)
p.add_argument('--target', default='aarch64-linux-musl', choices=['aarch64-linux-musl', 'x86_64-windows-gnu'])
a = p.parse_args()
root = pathlib.Path(__file__).resolve().parent
mb = root / 'vendor' / 'mbedtls'
sources = [root / n for n in ['main.c', 'net.c', 'auth.c', 'sms.c', 'sign.c', 'tests.c', 'kuro.c', 'kuro_tests.c']]
sources += [root / 'vendor' / 'cJSON.c'] + sorted((mb / 'library').glob('*.c'))
sources += [mb / '3rdparty/everest/library' / n for n in ['everest.c', 'x25519.c', 'Hacl_Curve25519_joined.c']]
sources += [mb / '3rdparty/p256-m/p256-m_driver_entrypoints.c', mb / '3rdparty/p256-m/p256-m/p256-m.c']
includes = [root, root / 'vendor', mb / 'include', mb / 'library', mb / '3rdparty/everest/include', mb / '3rdparty/everest/include/everest', mb / '3rdparty/everest/include/everest/kremlib', mb / '3rdparty/p256-m', mb / '3rdparty/p256-m/p256-m']
out = root / 'dist' / ('miyoushe-sign-c-arm64' if a.target.startswith('aarch64') else 'miyoushe-sign-c-windows.exe')
out.parent.mkdir(exist_ok=True)
args = ['cc', '-target', a.target, '-std=c11', '-D_POSIX_C_SOURCE=200809L', '-Oz', '-fno-ident', '-ffunction-sections', '-fdata-sections', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables']
if a.target.startswith('aarch64'):
    args += ['-static', '-Wl,--gc-sections', '-Wl,--build-id=none', '-s']
else:
    args += ['-lws2_32', '-lbcrypt', '-s']
for path in includes:
    args += ['-I', str(path)]
args += [str(s) for s in sources] + ['-o', str(out)]
# Response files avoid Windows' command-line length limit.
rsp = root / 'dist' / ('build-' + a.target + '.rsp')
import json
rsp.write_text('\n'.join(json.dumps(x) for x in args[1:]), encoding='utf-8')
subprocess.run([a.zig, 'cc', '@' + str(rsp)], cwd=root, check=True)
print(f'{out.name}: {out.stat().st_size:,} bytes', flush=True)
