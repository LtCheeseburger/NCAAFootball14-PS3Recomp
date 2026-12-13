"""Boot RPCS3 (no RenderDoc), play a key script, screenshot, and watch for a crash.

    python tools/rpcs3ref/drive_rpcs3.py <rpcs3 dir> <config.yml> <EBOOT.BIN> <out dir>
        [--keys "40:ENTER,48:ENTER,...|200-450/10:X"] [--secs 480] [--shot-every 15]

Keys go to the RPCS3 game window (input profile NcaaRef: Enter = START,
X = CROSS), which is brought to the front for each press. "a-b/s:KEY"
repeats a key every s seconds from a to b. Screenshots are copied from the
screen while the game window is in front. Stops early when the RPCS3 log shows
an access violation or the emulation freezes; prints the log lines that matter.
"""
import argparse, ctypes, ctypes.wintypes as wt, os, re, subprocess, time
from PIL import ImageGrab

u = ctypes.windll.user32
SCAN = {'ENTER': 0x1C, 'X': 0x2D, 'C': 0x2E, 'UP': 0x48, 'DOWN': 0x50, 'LEFT': 0x4B, 'RIGHT': 0x4D}
EXT = {'UP', 'DOWN', 'LEFT', 'RIGHT'}

class KI(ctypes.Structure):
    _fields_ = [('wVk', wt.WORD), ('wScan', wt.WORD), ('dwFlags', wt.DWORD), ('time', wt.DWORD), ('dwExtraInfo', ctypes.c_size_t)]
class INPUT(ctypes.Structure):
    class _U(ctypes.Union):
        _fields_ = [('ki', KI), ('pad', ctypes.c_byte * 32)]
    _anonymous_ = ('u',)
    _fields_ = [('type', wt.DWORD), ('u', _U)]

def game_window(pid):
    found = []
    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(h, _):
        p = wt.DWORD(); u.GetWindowThreadProcessId(h, ctypes.byref(p))
        if p.value == pid and u.IsWindowVisible(h):
            n = u.GetWindowTextLengthW(h); b = ctypes.create_unicode_buffer(n + 1)
            u.GetWindowTextW(h, b, n + 1)
            if 'FPS' in b.value: found.append(h)
        return True
    u.EnumWindows(cb, 0)
    return found[0] if found else None

def front(h):
    u.ShowWindow(h, 9); u.SetForegroundWindow(h); time.sleep(0.1)
    if u.GetForegroundWindow() != h:
        # Windows refuses focus changes from background processes; join the
        # foreground window's input queue for the call, then retry.
        k32 = ctypes.windll.kernel32
        fg = u.GetWindowThreadProcessId(u.GetForegroundWindow(), None); me = k32.GetCurrentThreadId()
        u.AttachThreadInput(me, fg, True)
        u.BringWindowToTop(h); u.SetForegroundWindow(h)
        u.AttachThreadInput(me, fg, False); time.sleep(0.15)
    return u.GetForegroundWindow() == h

def press(h, key):
    if not front(h): return False
    if key == 'ALT+C':   # RPCS3 game window: create an RSX capture (.rrc)
        for sc, up in ((0x38, 0), (0x2E, 0), (0x2E, 2), (0x38, 2)):
            i = INPUT(type=1); i.ki = KI(0, sc, 0x0008 | up, 0, 0)
            u.SendInput(1, ctypes.byref(i), ctypes.sizeof(INPUT)); time.sleep(0.1)
        return True
    sc = SCAN[key]; fl = 0x0008 | (0x0001 if key in EXT else 0)
    for up in (0, 0x0002):
        i = INPUT(type=1); i.ki = KI(0, sc, fl | up, 0, 0)
        u.SendInput(1, ctypes.byref(i), ctypes.sizeof(INPUT)); time.sleep(0.15)
    return True

def shot(h, path):
    if not front(h): return False
    r = wt.RECT(); u.GetClientRect(h, ctypes.byref(r)); p = wt.POINT(0, 0); u.ClientToScreen(h, ctypes.byref(p))
    ImageGrab.grab((p.x, p.y, p.x + r.right, p.y + r.bottom), all_screens=True).save(path)
    return True

def parse_keys(s):
    out = []
    for part in re.split(r'[|,]', s or ''):
        if not part: continue
        when, key = part.split(':')
        if '-' in when:
            rng, step = when.split('/'); a, b = rng.split('-')
            t = float(a)
            while t <= float(b): out.append((t, key.upper())); t += float(step)
        else:
            out.append((float(when), key.upper()))
    return sorted(out)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rpcs3'); ap.add_argument('config'); ap.add_argument('boot'); ap.add_argument('out')
    ap.add_argument('--keys', default=''); ap.add_argument('--secs', type=float, default=480)
    ap.add_argument('--shot-every', type=float, default=15)
    ap.add_argument('--user-id', default='')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    keys = parse_keys(a.keys)
    args = [os.path.join(a.rpcs3, 'rpcs3.exe'), '--no-gui', '--config', a.config]
    if keys: args += ['--input-config', 'NcaaRef']
    if a.user_id: args += ['--user-id', a.user_id]
    args.append(a.boot)
    log = next((p for p in (os.path.join(a.rpcs3, 'log', 'RPCS3.log'), os.path.join(a.rpcs3, 'RPCS3.log')) if os.path.exists(p)), None)
    p = subprocess.Popen(args, cwd=a.rpcs3)
    t0 = time.time(); ki = 0; next_shot = a.shot_every; verdict = 'timeout'
    try:
        while time.time() - t0 < a.secs:
            t = time.time() - t0
            if p.poll() is not None: verdict = 'exited %s' % p.returncode; break
            h = game_window(p.pid)
            if h and ki < len(keys) and t >= keys[ki][0]:
                print('%6.1f key %s %s' % (t, keys[ki][1], press(h, keys[ki][1])), flush=True); ki += 1
            if h and t >= next_shot:
                shot(h, os.path.join(a.out, 'shot_%04d.png' % int(t))); next_shot += a.shot_every
            if log and t > 20 and int(t) % 5 == 0 and os.path.getmtime(log) > t0 + 5:
                try: txt = open(log, 'rb').read().decode('utf-8', 'replace')
                except OSError: txt = ''   # RPCS3 may hold the log exclusively; checked after the run
                if 'Access violation' in txt or 'Emulation has been frozen' in txt:
                    verdict = 'crashed'
                    if h: shot(h, os.path.join(a.out, 'shot_crash.png'))
                    break
            time.sleep(0.2)
    finally:
        p.kill(); p.wait()
    print('verdict:', verdict, 'after %.0fs' % (time.time() - t0))
    if log:
        txt = open(log, 'rb').read().decode('utf-8', 'replace')
        lines = [l for l in txt.splitlines() if re.search(r'^.F |Access violation|Emulation has been frozen|Applied patch', l)]
        print('\n'.join(l[:220] for l in lines[:8]))

if __name__ == '__main__':
    main()
