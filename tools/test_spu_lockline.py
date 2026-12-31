"""The toolkit's lock for shared memory lines (spu_lockline_lock in runtime/spu/spu_coherency.c), under load.

Eight threads on two processors add to one number under the lock: the sum must be exact in each of the three modes
(SPU_LOCKLINE_SLEEP unset, 1, 0), and no mode may hang or take many times as long as the plain spin. The lock's text is
cut out of the source file, so the test follows it.  python tools/test_spu_lockline.py"""
import os, re, shutil, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'external', 'ps3recomp', 'runtime', 'spu', 'spu_coherency.c')
HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <intrin.h>
%s
#define THREADS 8
#define ROUNDS 150000
static volatile long long total; static long long plain;
static DWORD WINAPI run(LPVOID p)
{
    (void)p;
    for (int i = 0; i < ROUNDS; i++) {
        spu_lockline_lock();
        plain++; if ((i & 1023) == 0) SwitchToThread();      /* now and then the holder loses its processor */
        spu_lockline_unlock();
        for (volatile int k = 0; k < 20; k++) {}
    }
    return 0;
}
int main(void)
{
    HANDLE t[THREADS]; FILETIME c, e, k0, u0, k1, u1; LARGE_INTEGER f, a, b;
    SetProcessAffinityMask(GetCurrentProcess(), 3);
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a); GetProcessTimes(GetCurrentProcess(), &c, &e, &k0, &u0);
    for (int i = 0; i < THREADS; i++) t[i] = CreateThread(NULL, 0, run, NULL, 0, NULL);
    WaitForMultipleObjects(THREADS, t, TRUE, 120000);
    QueryPerformanceCounter(&b); GetProcessTimes(GetCurrentProcess(), &c, &e, &k1, &u1);
    const double wall = (double)(b.QuadPart - a.QuadPart) / f.QuadPart;
    const double cpu = ((k1.dwLowDateTime - k0.dwLowDateTime) + (u1.dwLowDateTime - u0.dwLowDateTime)) / 1e7;
    printf("%%lld %%.3f %%.3f\n", plain, wall, cpu);
    return plain == (long long)THREADS * ROUNDS ? 0 : 1;
}
'''
def main():
    gcc = shutil.which('gcc')
    if not gcc: print('SKIP: no gcc'); return 0
    text = open(SRC, encoding='utf-8', errors='replace').read()
    m = re.search(r'static volatile long g_lockline = 0;.*?void spu_lockline_unlock\(void\) \{[^\n]*\}', text, re.S)
    if not m: print('FAIL: the lock was not found in', SRC); return 1
    d = tempfile.mkdtemp(prefix='lockline_')
    try:
        c = os.path.join(d, 't.c'); exe = os.path.join(d, 't.exe')
        open(c, 'w', encoding='utf-8').write(HARNESS % m.group(0))
        r = subprocess.run([gcc, '-O2', '-w', '-o', exe, c, '-lsynchronization'], capture_output=True, text=True)
        if r.returncode: print('FAIL: compile\n' + r.stderr[-2000:]); return 1
        got = {}
        for mode in (None, '1', '0'):
            env = dict(os.environ); env.pop('SPU_LOCKLINE_SLEEP', None)
            if mode: env['SPU_LOCKLINE_SLEEP'] = mode
            r = subprocess.run([exe], capture_output=True, text=True, env=env, timeout=300)
            n, wall, cpu = r.stdout.split()
            got[mode] = (float(wall), float(cpu))
            print('SPU_LOCKLINE_SLEEP=%s: sum %s, %.2f s, %.2f s of processor time' % (mode or 'unset', n, float(wall), float(cpu)))
            if r.returncode: print('FAIL: the sum is wrong'); return 1
        if got[None][0] > 5 * got['0'][0] + 1: print('FAIL: the default lock took many times as long as the plain spin'); return 1
        print('PASS'); return 0
    finally:
        shutil.rmtree(d, ignore_errors=True)
if __name__ == '__main__': sys.exit(main())
