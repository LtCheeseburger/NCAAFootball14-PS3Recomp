"""Capture reference frames from RPCS3 with RenderDoc (run under qrenderdoc).

    qrenderdoc.exe --python tools/rpcs3ref/capture_rpcs3.py   (config: env RDREF_CFG=<json>)

The JSON names the RPCS3 exe, its arguments, an output folder, a key script
[[seconds, "KEY"], ...] sent to the RPCS3 game window (keyboard pad handler,
input profile NcaaRef: Enter = START, X = CROSS) and capture times in seconds.
Each capture lands as <out>/rpcs3_<seconds>s.rdc. RPCS3 is killed at the end.
The game window must be able to take focus: keys go to the foreground window.
"""
import ctypes, ctypes.wintypes as wt, json, os, sys, time, traceback
import renderdoc as rd

CFG = json.load(open(os.environ['RDREF_CFG']))
OUT = CFG['out']
os.makedirs(OUT, exist_ok=True)
LOG = open(os.path.join(OUT, 'capture_log.txt'), 'w')
def log(*a):
    LOG.write(' '.join(str(x) for x in a) + '\n'); LOG.flush()

user32 = ctypes.windll.user32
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
        p = wt.DWORD(); user32.GetWindowThreadProcessId(h, ctypes.byref(p))
        if p.value == pid and user32.IsWindowVisible(h):
            n = user32.GetWindowTextLengthW(h); b = ctypes.create_unicode_buffer(n + 1)
            user32.GetWindowTextW(h, b, n + 1)
            if 'FPS' in b.value or 'BLUS31159' in b.value or 'NCAA' in b.value: found.append(h)
        return True
    user32.EnumWindows(cb, 0)
    return found[0] if found else None

def press(pid, key):
    h = game_window(pid)
    if h:
        user32.ShowWindow(h, 9); user32.SetForegroundWindow(h)
        time.sleep(0.05)
    sc = SCAN[key]; fl = 0x0008 | (0x0001 if key in EXT else 0)
    for up in (0, 0x0002):
        i = INPUT(type=1); i.ki = KI(0, sc, fl | up, 0, 0)
        user32.SendInput(1, ctypes.byref(i), ctypes.sizeof(INPUT))
        time.sleep(0.15)
    return h is not None

def main():
    opts = rd.CaptureOptions()
    res = rd.ExecuteAndInject(CFG['exe'], os.path.dirname(CFG['exe']), CFG['args'], [],
                              os.path.join(OUT, 'rd'), opts, False)
    log('inject', res.result, res.ident)
    if res.ident == 0: return
    tc = rd.CreateTargetControl('', res.ident, 'rpcs3ref', True)
    log('target', tc.GetTarget() if tc else None, 'pid', tc.GetPID() if tc else None)
    pid = tc.GetPID()
    keys = sorted(CFG['keys']); caps = sorted(CFG['captures'])
    t0 = time.time(); end = max(caps + [k[0] for k in keys]) + CFG.get('tail', 25)
    ki = ci = 0
    while time.time() - t0 < end:
        t = time.time() - t0
        if ki < len(keys) and t >= keys[ki][0]:
            ok = press(pid, keys[ki][1]); log('%.1f key %s window=%s' % (t, keys[ki][1], ok)); ki += 1
        if ci < len(caps) and t >= caps[ci]:
            tc.TriggerCapture(1); log('%.1f trigger %d' % (t, caps[ci])); ci += 1
        msg = tc.ReceiveMessage(None)
        if msg.type == rd.TargetControlMessageType.NewCapture:
            nc = msg.newCapture
            dst = os.path.join(OUT, 'rpcs3_%04d_frame%d.rdc' % (int(t), nc.frameNumber))
            tc.CopyCapture(nc.captureId, dst)
            log('%.1f capture id=%d frame=%d -> %s' % (t, nc.captureId, nc.frameNumber, dst))
        elif msg.type == rd.TargetControlMessageType.Disconnected:
            log('%.1f target disconnected' % t); break
        time.sleep(0.02)
    # let copies finish
    t1 = time.time()
    while time.time() - t1 < 10:
        msg = tc.ReceiveMessage(None)
        if msg.type == rd.TargetControlMessageType.NewCapture:
            nc = msg.newCapture
            dst = os.path.join(OUT, 'rpcs3_late_frame%d.rdc' % nc.frameNumber)
            tc.CopyCapture(nc.captureId, dst); log('late capture -> %s' % dst)
        time.sleep(0.05)
    tc.Shutdown()
    os.system('taskkill /F /PID %d >NUL 2>&1' % pid)
    log('done')

try:
    main()
except Exception:
    log(traceback.format_exc())
LOG.close()
os._exit(0)
