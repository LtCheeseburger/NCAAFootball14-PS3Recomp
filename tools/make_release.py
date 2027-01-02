"""Assemble the release package: our programs, and everything setup needs on a
PC without Visual Studio, Python or Git. It never contains game code or data.

  python -I tools/make_release.py --host <build folder> --out <folder> [--name NAME]

--host is a build of game/ with -DNCAA_GAME_DLL=ON (ncaa14.exe and ncaa14.lib).
Everything comes from this PC: LLVM (NCAA_LLVM or C:\\Program Files\\LLVM), the
Python that runs this script, Visual Studio's redistributable runtime files and
Cargo's local packages. The package is checked before it is packed: a private
path, a game file or generated game code in it stops the script.
"""
import argparse, glob, hashlib, json, os, re, shutil, subprocess, sys, time, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import build_game_dll, setup_game

VC = r'C:\Program Files\Microsoft Visual Studio\2022'
SCRIPTS = ('run_game.bat', 'setup_game.py', 'build_game_dll.py', 'lift_all.py', 'extract_spu_modules.py', 'lift_spu_modules.py',
           'lift_spu_elf_segments.py', 'ppu_hotfix.py', 'native_vmx.py', 'spu_hotfix.py', 'ppu_rewrite.py', 'spu_modules.py', 'check_setup.py', 'copy_game.py', 'install_cfbr.py', 'make_hdd0_view.py', 'perf_report.py',
           'update.py', 'make_mod.py', 'cfbr_v21_texts.json')
PY_DLLS = ('_ctypes.pyd', 'libffi-7.dll', 'libffi-8.dll', '_multiprocessing.pyd', '_socket.pyd', 'select.pyd', '_queue.pyd', 'unicodedata.pyd')
PY_SKIP = {'test', 'tests', 'idlelib', 'tkinter', 'turtledemo', 'site-packages', '__pycache__', 'ensurepip', 'lib2to3', 'distutils',
           'sqlite3', 'venv', 'pydoc_data', 'msilib', 'curses', 'dbm', 'wsgiref'}


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)


def tree(src, dst, keep=lambda rel: True, skip=()):
    n = 0
    for folder, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if d not in skip]
        for f in files:
            rel = os.path.relpath(os.path.join(folder, f), src)
            if keep(rel):
                copy(os.path.join(folder, f), os.path.join(dst, rel)); n += 1
    return n


def launcher(work):
    """Build launcher/ with this PC's folders taken out of its messages."""
    home = os.path.expanduser('~')
    env = dict(os.environ, CARGO_TARGET_DIR=work,
               CARGO_ENCODED_RUSTFLAGS='\x1f'.join(['--remap-path-prefix=' + os.path.join(home, '.cargo') + '=cargo',
                                                    '--remap-path-prefix=' + ROOT + '=ncaa14', '--remap-path-prefix=' + work + '=build',
                                                    '-Ctarget-feature=+crt-static']))
    subprocess.run(['cargo', 'build', '--release', '--offline', '--locked', '--manifest-path', os.path.join(ROOT, 'launcher', 'Cargo.toml')],
                   check=True, env=env)
    return os.path.join(work, 'release', 'ncaa14-launcher.exe')


def rust_licences(out):
    r = subprocess.run(['cargo', 'metadata', '--offline', '--locked', '--format-version', '1', '--filter-platform', 'x86_64-pc-windows-msvc',
                        '--manifest-path', os.path.join(ROOT, 'launcher', 'Cargo.toml')], capture_output=True, check=True)
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('Rust packages used by NCAA14-Launcher.exe, with the licence texts they ship.\n')
        for p in sorted(json.loads(r.stdout)['packages'], key=lambda p: p['name']):
            if p['source'] is None: continue
            f.write(f'\n{"=" * 78}\n{p["name"]} {p["version"]}   {p["license"]}\n{p["repository"] or ""}\n')
            d = os.path.dirname(p['manifest_path'])
            for t in sorted(glob.glob(d + '/LICEN[SC]E*') + glob.glob(d + '/COPYING*') + glob.glob(d + '/fonts/*.txt')):
                if os.path.isfile(t):
                    with open(t, encoding='utf-8', errors='replace') as g:
                        f.write(f'\n--- {os.path.basename(t)}\n{g.read().strip()}\n')


def check(folder, builds=()):
    """Nothing private, nothing of the game. builds: folders of this PC that programs were built in."""
    private = [os.path.expanduser('~').lower().encode(), os.path.basename(os.path.expanduser('~')).lower().encode() + b'\\',
               ROOT.lower().encode(), ROOT.replace('\\', '/').lower().encode()]
    for b in builds:
        b = os.path.abspath(b).lower()
        private += [b.encode(), b.replace('\\', '/').encode()]
    bad = []
    for d, _, files in os.walk(folder):
        for f in files:
            p = os.path.join(d, f); rel = os.path.relpath(p, folder)
            low = f.lower()
            if low.endswith(('.elf', '.bin', '.self', '.sprx', '.ast', '.sbs', '.edat', '.sfo', '.pdb', '.dmp', '.log', '.obj')) or low.startswith('game.dll') and low != 'game_dll.h':
                bad.append(f'{rel}: this kind of file does not belong in a release'); continue
            with open(p, 'rb') as g: data = g.read()
            if data[:4] == b'SCE\0' or data[:4] == b'\x7fELF' or data[:4] == b'BGFA':
                bad.append(f'{rel}: a PS3 file')
            if re.search(rb'void (\w+_spu_)?func_[0-9A-F]{8}\((ppu|spu)_context\s*\* ?ctx\)\s*\{', data):
                bad.append(f'{rel}: generated game code')
            text = data.lower()
            bad += [f'{rel}: holds a private path' for s in private if s in text or s.decode().encode('utf-16le') in text]
    exe = os.path.join(folder, 'ncaa14.exe')
    if os.path.getsize(exe) > 20e6:
        bad.append(f'ncaa14.exe is {os.path.getsize(exe) / 1e6:.0f} MB: it holds the recompiled game. Build with -DNCAA_GAME_DLL=ON')
    if bad: raise SystemExit('The package is not safe to publish:\n  ' + '\n  '.join(sorted(set(bad))[:40]))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--host', required=True)
    ap.add_argument('--out', required=True, help='a new folder')
    ap.add_argument('--name', default='NCAA14-ModTest-Alpha-2')
    ap.add_argument('--no-zip', action='store_true')
    a = ap.parse_args()
    out = os.path.join(os.path.abspath(a.out), a.name)
    if os.path.exists(out): raise SystemExit(f'{out} exists. Choose a new folder.')
    tk, up = os.path.join(out, 'external', 'ps3recomp'), os.path.join(ROOT, 'external', 'ps3recomp')

    for f in ('ncaa14.exe', 'ncaa14.lib'): copy(os.path.join(a.host, f), os.path.join(out, f))
    crt = sorted(glob.glob(VC + r'\*\VC\Redist\MSVC\14*\x64\Microsoft.VC143.CRT'))
    if not crt: raise SystemExit('Visual Studio redistributable files not found')
    for f in ('msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll'): copy(os.path.join(crt[-1], f), os.path.join(out, f))
    copy(launcher(os.path.join(os.path.abspath(a.out), 'launcher-build')), os.path.join(out, 'NCAA14-Launcher.exe'))

    for f in SCRIPTS: copy(os.path.join(HERE, f), os.path.join(out, 'tools', f))
    tree(os.path.join(ROOT, 'game', 'dll'), os.path.join(out, 'game', 'dll'))
    tree(os.path.join(up, 'tools'), os.path.join(tk, 'tools'), lambda r: r.endswith('.py') and os.sep not in r)
    tree(os.path.join(up, 'include'), os.path.join(tk, 'include'))
    for d in ('spu', 'ppu'):
        tree(os.path.join(up, 'runtime', d), os.path.join(tk, 'runtime', d), lambda r: os.sep not in r and (r.endswith('.h') or r == 'spu_dispatch_mt.c'))

    llvm = build_game_dll.find_llvm()
    for f in ('clang.exe', 'lld-link.exe'): copy(os.path.join(llvm, f), os.path.join(out, 'llvm', 'bin', f))
    inc = sorted(glob.glob(os.path.join(llvm, '..', 'lib', 'clang', '*', 'include')))[-1]
    ver = os.path.basename(os.path.dirname(inc))
    # The x86 headers in the top folder; the subfolders serve CUDA, HLSL and the like.
    tree(inc, os.path.join(out, 'llvm', 'lib', 'clang', ver, 'include'), lambda r: os.sep not in r and not r.startswith(('arm', 'riscv', 'altivec', 'opencl', 'hexagon', 'hvx', 'sifive', 'andes', 'vecintrin')))

    py = sys.base_prefix
    for f in ['python.exe', 'python3.dll', 'python%d%d.dll' % sys.version_info[:2], 'vcruntime140.dll', 'vcruntime140_1.dll']:
        if os.path.exists(os.path.join(py, f)): copy(os.path.join(py, f), os.path.join(out, 'python', f))
    for f in PY_DLLS:
        if os.path.exists(os.path.join(py, 'DLLs', f)): copy(os.path.join(py, 'DLLs', f), os.path.join(out, 'python', 'DLLs', f))
    tree(os.path.join(py, 'Lib'), os.path.join(out, 'python', 'Lib'), lambda r: r.endswith('.py'), PY_SKIP)

    lic = os.path.join(out, 'licenses')
    copy(os.path.join(ROOT, 'LICENSE'), os.path.join(lic, 'NCAA14-recompilation.txt'))
    copy(os.path.join(up, 'LICENSE'), os.path.join(lic, 'ps3recomp.txt'))
    copy(os.path.join(ROOT, 'docs', 'licenses', 'FSR1.txt'), os.path.join(lic, 'FSR1.txt'))
    copy(os.path.join(py, 'LICENSE.txt'), os.path.join(lic, 'Python.txt'))
    with open(os.path.join(a.host, 'CMakeCache.txt'), encoding='utf-8') as f:
        sdl = re.search(r'^SDL3_SOURCE_DIR:\w+=(.+)$', f.read(), re.M).group(1)
    copy(os.path.join(sdl, 'LICENSE.txt'), os.path.join(lic, 'SDL3.txt'))
    sysroot = subprocess.run(['rustc', '--print', 'sysroot'], capture_output=True, text=True, check=True).stdout.strip()
    texts = glob.glob(os.path.join(sysroot, 'share', 'doc', 'rust', 'licenses')) or glob.glob(os.path.join(sysroot, '..', '*', 'share', 'doc', 'rust', 'licenses'))
    with open(os.path.join(lic, 'LLVM.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('clang.exe, lld-link.exe and the headers in llvm\\lib: The LLVM Project, https://llvm.org, unmodified.\n'
                'Apache License 2.0 with LLVM exceptions.\n\n')
        for n in ('LLVM-exception.txt', 'Apache-2.0.txt'):
            with open(os.path.join(texts[0], n), encoding='utf-8') as g: f.write(g.read().strip() + '\n\n' + '=' * 78 + '\n\n')
    rust_licences(os.path.join(lic, 'Rust-packages.txt'))
    with open(os.path.join(lic, 'Microsoft-runtime.txt'), 'w', newline='\n') as f:
        f.write('msvcp140.dll, vcruntime140.dll and vcruntime140_1.dll are Microsoft Visual C++ runtime files,\n'
                'distributed unmodified under the Visual Studio licence terms for redistributable files.\n')

    copy(os.path.join(ROOT, 'docs', 'release-readme.txt'), os.path.join(out, 'README.txt'))
    recipe = setup_game.recipe()
    with open(os.path.join(out, 'recipe.txt'), 'w') as f: f.write(recipe)
    # The packaged copy must give the same answer, or setup would never count as finished.
    got = subprocess.run([os.path.join(out, 'python', 'python.exe'), '-I', os.path.join(out, 'tools', 'setup_game.py'), '--recipe'],
                         capture_output=True, text=True).stdout.strip()
    if got != recipe: raise SystemExit(f'the packaged files differ from the project ({got or "no answer"} instead of {recipe})')
    for d, dirs, _ in os.walk(out):
        if '__pycache__' in dirs: shutil.rmtree(os.path.join(d, '__pycache__'))
    # For tools/update.py: which release this is, when it was made, and which files belong to it.
    files = [os.path.relpath(os.path.join(d, f), out).replace(os.sep, '/') for d, _, fs in os.walk(out) for f in fs]
    with open(os.path.join(out, 'release.json'), 'w', newline='\n') as f:
        json.dump({'tag': a.name.replace('NCAA14-', '', 1), 'built': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()), 'files': sorted(files + ['release.json'])}, f, indent=0)
    check(out, (a.host, os.path.dirname(out)))
    size = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(out) for f in fs)
    print(f'{out}: {size / 1e6:.0f} MB, checked: no game code, no private paths')
    if a.no_zip: return
    path = out + '.zip'
    with zipfile.ZipFile(path, 'x', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for d, _, files in os.walk(out):
            for f in sorted(files):
                p = os.path.join(d, f); z.write(p, os.path.relpath(p, os.path.dirname(out)))
    with open(path, 'rb') as f: digest = hashlib.sha256(f.read()).hexdigest()
    with open(os.path.join(os.path.dirname(path), 'SHA256SUMS.txt'), 'w', newline='\n') as f: f.write(f'{digest}  {os.path.basename(path)}\n')
    print(f'{path}: {os.path.getsize(path) / 1e6:.0f} MB\n{digest}')


if __name__ == '__main__':
    main()
