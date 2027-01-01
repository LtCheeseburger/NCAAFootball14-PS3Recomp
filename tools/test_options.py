"""The PC options of the game's own menu (game/options.cpp): what is read from the two files in run, and what is written to them."""
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
MSYS = r'C:\msys64\ucrt64\bin'
cxx = os.environ.get('CXX') or (os.path.join(MSYS, 'g++.exe') if os.path.exists(os.path.join(MSYS, 'g++.exe')) else shutil.which('g++'))
MAIN = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "options.h"
static int live(const char* name, const char* value) { return !strcmp(name, "RSX_AO") || !strcmp(name, "RSX_BRIGHTNESS"); }
int main(int n, char** a)            /* folder, then NAME=number to set; prints every name with its value, and what save said */
{
    ncaa_option_live = live; ncaa_options_load(a[1]);
    for (int i = 2; i < n; i++) { const std::string t = a[i]; const size_t e = t.find('='); for (auto& o : ncaa_options()) if (o.name == t.substr(0, e)) ncaa_option_set(o, atoi(t.c_str() + e + 1)); }
    for (auto& o : ncaa_options()) printf("%s=%d ", o.name.c_str(), o.value);
    const bool again = ncaa_options_restart(), before = ncaa_options_changed(), saved = ncaa_options_save(), after = ncaa_options_changed();
    printf("\n%s%s %s %s\n", again ? "restart " : "", before ? "changed" : "same", saved ? "saved" : "failed", after ? "changed" : "same");
}
'''
if not cxx: sys.exit('no C++ compiler')
d = tempfile.mkdtemp()
try:
    src, exe, run = os.path.join(d, 'o.cpp'), os.path.join(d, 'o.exe'), os.path.join(d, 'run'); open(src, 'w').write(MAIN)
    env = dict(os.environ, PATH=MSYS + os.pathsep + os.environ.get('PATH', ''))
    subprocess.run([cxx, '-std=c++17', '-O1', '-static', '-I', os.path.join(ROOT, 'game'), '-o', exe, src, os.path.join(ROOT, 'game', 'options.cpp')], check=True, env=env)
    def go(*a):
        out = subprocess.run([exe, run, *a], capture_output=True, text=True, env=env, check=True).stdout.splitlines()
        return dict(p.split('=') for p in out[0].split()), out[1]
    def put(name, text): os.makedirs(run, exist_ok=True); open(os.path.join(run, name), 'w', newline='').write(text)
    def get(name): return open(os.path.join(run, name), newline='').read() if os.path.exists(os.path.join(run, name)) else None

    v, said = go(); assert len(v) == 22 and v['RSX_SCALE'] == '0' and v['RSX_BRIGHTNESS'] == '100' and v['RSX_HDR_WHITE'] == '200' and said == 'same saved same', (v, said)
    assert get('picture.txt') is None and get('performance.txt') is None, 'nothing changed: no file'
    v, said = go('RSX_SCALE=2', 'RSX_AO=40'); assert said == 'restart changed saved same', said
    _, said = go('RSX_BRIGHTNESS=110', 'RSX_BLOOM=900', 'RSX_AA=3'); assert said == 'changed saved same' and 'RSX_BRIGHTNESS=110\n' in get('picture.txt') and 'RSX_BLOOM=100\n' in get('picture.txt'), said
    _, said = go('RSX_BRIGHTNESS=100', 'RSX_SCALE=0'); assert said == 'changed saved same', ('back to what this start runs with: no new start', said); go('RSX_SCALE=2')
    t = get('picture.txt'); assert 'RSX_SCALE=1440p\n' in t and 'RSX_AO=40\n' in t and 'RSX_FPS=0\n' in t and len(t.splitlines()) == 20 and get('performance.txt') is None, t
    # What the launcher wrote, a line that is not ours, and values that nobody knows.
    put('picture.txt', 'RSX_SCALE=2160p\r\nRSX_FPS=max\r\nRSX_HDR_PEAK=800\r\nRSX_AA=msaa\r\nRSX_DOF=900\r\nRSX_GLARE=x\r\n'); put('performance.txt', 'NCAA_PLAY_FPS=auto\nNCAA_PRIORITY=high\n')
    v, said = go('NCAA_PLAY_FPS=2'); assert (v['RSX_SCALE'], v['RSX_FPS'], v['RSX_AA'], v['RSX_DOF'], v['RSX_GLARE'], v['NCAA_PRIORITY']) == ('3', '6', '0', '100', '100', '1'), v
    assert get('performance.txt') == 'NCAA_PLAY_FPS=30\nNCAA_PRIORITY=high\n' and get('picture.txt').startswith('RSX_SCALE=2160p\r\n'), 'only the file that changed is written'
    go('RSX_SCALE=1'); t = get('picture.txt'); assert 'RSX_SCALE=1080p\n' in t and 'RSX_FPS=max\n' in t and t.endswith('RSX_HDR_PEAK=800\n'), t
    # A file that cannot be written: that is said, and the old one stays.
    os.remove(os.path.join(run, 'performance.txt')); os.mkdir(os.path.join(run, 'performance.txt'))
    _, said = go('NCAA_PRIORITY=1'); assert said == 'restart changed failed changed', said
    # Each option is one that run_game.bat takes from its file.
    bat = open(os.path.join(HERE, 'run_game.bat'), encoding='utf-8').read(); missing = [n for n in v if not any(f' {n} ' in f' {l.split(" in (", 2)[-1].split(")")[0]} ' for l in bat.splitlines() if l.startswith('for /f'))]
    assert not missing, missing
    print('options: ok')
finally: shutil.rmtree(d, ignore_errors=True)
