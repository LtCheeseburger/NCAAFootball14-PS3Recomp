"""Our script in a menu file (tools/menu_script.py, game/menus.cpp), on a made-up file: it comes last, what was there stays, and a file that has
a script of ours already gets the new one in its place. Two of them called each other without end, and the game crashed."""
import importlib.util, os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
MSYS = r'C:\msys64\ucrt64\bin'
cxx = os.environ.get('CXX') or (os.path.join(MSYS, 'g++.exe') if os.path.exists(os.path.join(MSYS, 'g++.exe')) else shutil.which('g++'))
MAIN = r'''
#define NCAA_MENUS_TEST
#include "menus.cpp"
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)
const ncaa_menu_part* ncaa_menus;
static Bytes c, m;
static uint32_t frame(void) { return get(m, get(m, 0x10 + 4) + 20); }
static uint32_t record(uint32_t i) { return get(m, get(m, get(m, 0x14) + 20) + 4) ? get(m, get(m, get(m, get(m, 0x14) + 20) + 4) + 4 * i) : 0; }
int main()
{
    ncaa_menus_start(); CHECK(ncaa_menus);
    /* The texts: one, "theirs". */
    c.assign(0x40, 0); memcpy(c.data(), "Apt1", 4); put(c, 0x14, 0x20); put(c, 0x18, 1); put(c, 0x1C, 0x20); put(c, 0x20, 1); put(c, 0x24, 0x30); memcpy(&c[0x30], "theirs", 7);
    /* The movie: at 0x20 its head, 0x40 the first picture with two things to do, 0x50 their list: a script (0x60, code 0x70) and something else (0x68). */
    m.assign(0x90, 0); memcpy(m.data(), "Apt Data", 8); put(m, 0x30, 1); put(m, 0x34, 0x40); put(m, 0x40, 2); put(m, 0x44, 0x50); put(m, 0x50, 0x60); put(m, 0x54, 0x68);
    put(m, 0x60, 1); put(m, 0x64, 0x70); put(m, 0x68, 3); m[0x70] = 0x88; put(m, 0x74, 1); put(m, 0x78, 0x80); put(m, 0x80, 0);
    const uint32_t texts = sizeof menus_texts / sizeof *menus_texts;
    size_t once = 0;
    for (int round = 1; round <= 3; round++) {
        CHECK(add(c, m));
        const uint32_t list = get(m, 0x44);
        CHECK(get(m, 0x40) == 3);                                /* theirs, something else, and ours: once, however often it was added */
        CHECK(get(m, list) == 0x60 && get(m, list + 4) == 0x68 && !ours(c, m, 0x60) && !ours(c, m, 0x68) && ours(c, m, get(m, list + 8)));
        CHECK(get(c, 0x18) == 1 + texts * round && !memcmp(&c[get(c, get(c, 0x1C) + 4)], "theirs", 7));
        const uint32_t code = get(m, get(m, list + 8) + 4), table = get(m, code + 8);
        CHECK(get(m, code + 4) == texts && !strcmp((const char*)&c[get(c, get(c, 0x1C) + 8 * get(m, table) + 4)], menus_texts[0]));
        if (!once) once = m.size();
    }
    Bytes none(0x10, 0); CHECK(!add(none, m));
    puts("ok"); return 0;
}
'''

def refused(t, text):
    try: t.same_names(text, 'x.as')
    except SystemExit as e: return str(e)

if not cxx: sys.exit('no C++ compiler')
spec = importlib.util.spec_from_file_location('menu_script', os.path.join(HERE, 'menu_script.py')); t = importlib.util.module_from_spec(spec); spec.loader.exec_module(t)
assert refused(t, 'recomp.Popup = function(a) { }; recomp.popup = 1;'), 'two names that differ only in capitals have to be refused'
assert not refused(t, 'recomp.Popup = function(a) { }; recomp.Popup(1);')
r = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'menu_script.py'), '--check'], capture_output=True, text=True); assert r.returncode == 0, r.stdout + r.stderr
d = tempfile.mkdtemp()
try:
    src, exe = os.path.join(d, 'm.cpp'), os.path.join(d, 'm.exe'); open(src, 'w').write(MAIN)
    env = dict(os.environ, PATH=MSYS + os.pathsep + os.environ.get('PATH', '')); env.pop('NCAA_MENUS', None)
    subprocess.run([cxx, '-std=c++17', '-O1', '-static', '-I', os.path.join(ROOT, 'game'), '-o', exe, src], check=True, env=env)
    r = subprocess.run([exe], capture_output=True, text=True, env=env); print('menus:', r.stdout.strip()); sys.exit(r.returncode)
finally: shutil.rmtree(d, ignore_errors=True)
