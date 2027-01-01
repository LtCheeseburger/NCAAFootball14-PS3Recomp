"""The mod loader (game/mods.cpp) on made-up folders: which file is opened, and how a folder is listed."""
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
MSYS = r'C:\msys64\ucrt64\bin'
cxx = os.environ.get('CXX') or (os.path.join(MSYS, 'g++.exe') if os.path.exists(os.path.join(MSYS, 'g++.exe')) else shutil.which('g++'))
MAIN = r'''
#include <stdio.h>
#include <string.h>
#include "ps3emu/vfs_layer.h"
#include "mods.h"
const ps3_vfs_layer* ps3_vfs_over = nullptr;      /* "C" from the header */
int main(int n, char** a)            /* disc update, then "path" or "list:folder" */
{
    ncaa_mods_start(a[1], a[2]);
    printf("%s\n", ncaa_mods_names());
    for (int i = 3; i < n; i++) {
        if (strncmp(a[i], "list:", 5)) { char p[1024]; snprintf(p, sizeof p, "%s", a[i]); if (ps3_vfs_over) ps3_vfs_over->path(p, sizeof p); puts(p); continue; }
        char p[1024]; snprintf(p, sizeof p, "%s", a[i] + 5); if (ps3_vfs_over) ps3_vfs_over->path(p, sizeof p);
        void* l = ps3_vfs_over ? ps3_vfs_over->open(p) : nullptr;
        if (!l) { puts("as it is"); continue; }
        while (const char* e = ps3_vfs_over->next(l)) printf("%s|", e);
        puts(""); ps3_vfs_over->close(l);
    }
}
'''


def main():
    if os.name != 'nt' or not cxx: return print('mods: skipped, needs Windows and g++')
    with tempfile.TemporaryDirectory() as t:
        t = os.path.realpath(t); exe = os.path.join(t, 'mods.exe')
        with open(os.path.join(t, 'main.cpp'), 'w') as f: f.write(MAIN)
        env = dict(os.environ, PATH=os.path.dirname(cxx) + os.pathsep + os.environ['PATH'])
        subprocess.run([cxx, '-std=c++17', '-O1', '-Wall', '-Werror', '-static', '-I', os.path.join(ROOT, 'game'), '-I', os.path.join(ROOT, 'external', 'ps3recomp', 'include'),
                        os.path.join(t, 'main.cpp'), os.path.join(ROOT, 'game', 'mods.cpp'), '-o', exe], check=True, env=env)
        def put(path, text='x'):
            p = os.path.join(t, *path.split('/')); os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, 'w') as f: f.write(text)
        for p in ('disc/PS3_GAME/USRDIR/qkl_boot.AST', 'disc/PS3_GAME/USRDIR/data/a.sbs', 'hdd/game/BLUS31159/USRDIR/DLC/qkl_patch.ast.edat', 'hdd/game/BLUS31159/PARAM.SFO',
                  'mods/big/mod.json', 'mods/big/disc/PS3_GAME/USRDIR/qkl_boot.ast', 'mods/big/update/USRDIR/DLC/UNIF/meta.edat', 'mods/big/update/USRDIR/DLC/qkl_patch.ast.edat',
                  'mods/big/update/USRDIR/DLC/qkl_patch.ast.edat.dec', 'mods/big/disc/PS3_GAME/USRDIR/new.bin',
                  'mods/small/update/USRDIR/DLC/UNIF/meta.edat', 'mods/small/update/USRDIR/DLC/AAA/x', 'mods/unused/disc/PS3_GAME/USRDIR/data/a.sbs'): put(p)
        disc, hdd, mods = (os.path.join(t, d) for d in ('disc', 'hdd', 'mods'))
        # The start script names its folders like this.
        disc = os.path.join(t, 'mods', '..', 'disc'); update = hdd + '/game/BLUS31159'
        def run(listed, *asked, **more):
            with open(os.path.join(mods, 'mods.txt'), 'w', newline='') as f: f.write(listed)
            e = {k: v for k, v in os.environ.items() if k != 'NCAA_MODS'}
            r = subprocess.run([exe, disc, update, *asked], capture_output=True, text=True, env={**e, 'NCAA_MODS': mods, **more})
            assert r.returncode == 0, r
            return [l.replace(t, '').replace('\\', '/') for l in r.stdout.splitlines()], r.stderr
        boot, dlc = disc + '/PS3_GAME/USRDIR/qkl_boot.ast', update + '/USRDIR/DLC'
        asked = [boot, disc + '/USRDIR/new.bin', disc + '/PS3_GAME/USRDIR/data/a.sbs', dlc + '/UNIF/meta.edat', dlc + '/UNIF', dlc, hdd + '/game/OTHER/USRDIR/DLC', 'list:' + dlc, 'list:' + dlc + '/UNIF', 'list:' + disc + '/PS3_GAME/USRDIR/data']
        same = [a.replace(t, '').replace('\\', '/') for a in asked[:7]] + ['as it is'] * 3
        # No mod: nothing changes.
        for listed, more in (('', {}), ('off big\r\noff small\n', {}), ('on big\n', {'NCAA_MODS': '0'})):
            got, _ = run(listed, *asked, **more); assert got == ['none'] + same, got
        got, err = run('on big\r\non gone\noff unused\non small\non ..\\hdd\n', *asked)
        d, b, s = '/hdd/game/BLUS31159/USRDIR/DLC', '/mods/big/update/USRDIR/DLC', '/mods/small/update/USRDIR/DLC'
        assert got == ['big, small', '/mods/big/disc/PS3_GAME/USRDIR/qkl_boot.ast', '/mods/big/disc/PS3_GAME/USRDIR/new.bin', same[2], s + '/UNIF/meta.edat', s + '/UNIF', d, same[6],
                       f'{d}/.|{d}/..|{s}/AAA|{b}/qkl_patch.ast.edat|{s}/UNIF|', f'{s}/UNIF/.|{s}/UNIF/..|{s}/UNIF/meta.edat|', 'as it is'], got
        assert 'gone is in mods.txt' in err and 'hdd' not in err, err
        # The last one wins.
        got, _ = run('on small\non big\n', *asked); assert got[4] == b + '/UNIF/meta.edat', got
    print('mods: ok')


if __name__ == '__main__':
    main()
