"""Every system call that writes into game memory is announced.

Pages of unchanged meshes and textures are read-only (runtime/memory/vm_watch.h in the toolkit). Windows does not fault on such a
page, it fails the call: a read comes back short, a packet is lost. So a call that fills game memory stands between
vm_host_write_begin and vm_host_write_end, and so does a change of a page's protection.

This looks at every such call in the port and the toolkit. Those listed below fill the program's own memory. A new one fails the
test until it is announced, or found to fill own memory and added to the list."""
import os, re, sys
from collections import Counter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KIT = os.path.join(ROOT, 'external', 'ps3recomp')
CALL = re.compile(r'(?<![\w.>])(fread|fread_s|fgets|_read|ReadFile|ReadFileEx|ReadFileScatter|recv|recvfrom|WSARecv|WSARecvFrom|'
                  r'DeviceIoControl|ReadProcessMemory|NtReadFile|BCryptGenRandom|VirtualAlloc|VirtualProtect|VirtualFree)\s*\(')
# file: calls that fill the program's own memory (or change the protection of memory that is not the game's, or run before it does)
OWN = {
    'game/main.cpp': {'VirtualAlloc': 2},                    # the arena itself; its first-touch handler, behind the watch's own
    'game/mods.cpp': {'ReadFile': 1, 'fread': 1},            # read() runs inside fs_timed_read, whose callers announce; the loader's own small files
    'game/options.cpp': {'fread': 1},                        # picture.txt and performance.txt
    'game/menus.cpp': {'fgets': 1},                          # edition.txt
    'game/perf_log.cpp': {'DeviceIoControl': 1},
    'game/rsx_replay.c': {'fread': 1, 'VirtualAlloc': 4},
    'game/sdl_input.cpp': {'fgets': 1},                      # the file of NCAA_PAD_TEST
    'game/shader_programs.cpp': {'fread': 3, 'ReadFile': 1},
    'game/slow_frames.cpp': {'VirtualAlloc': 1},
    'game/spu_idle.c': {'VirtualAlloc': 1},
    'runtime/memory/vm.h': {'VirtualAlloc': 4, 'VirtualFree': 4},        # vm_init and vm_shutdown
    'runtime/memory/vm_watch.c': {'VirtualAlloc': 1, 'VirtualProtect': 2},
    'runtime/ppu/ppu_fs.cpp': {'fread': 3},                  # a file's header, an encrypted file; fs_timed_read: its callers announce
    'runtime/ppu/ppu_loader.cpp': {'ReadProcessMemory': 1, 'fread': 1, 'VirtualAlloc': 2, 'VirtualProtect': 5},   # guard page aid, code patch
    'runtime/prx/prx_loader.c': {'fread': 1},
    'runtime/syscalls/lv2_register.c': {'fread': 1},
    'libs/codec/cellGifDec.c': {'fread': 1}, 'libs/codec/cellJpgDec.c': {'fread': 1}, 'libs/codec/cellPngDec.c': {'fread': 1},
    'libs/filesystem/cellFsUtility.c': {'fread': 1},
    'libs/filesystem/edat.c': {'fread': 7},
    'libs/font/cellFont.c': {'fread': 1},
    'libs/input/cellPad.c': {'fgets': 1},
    'libs/network/cellHttp.c': {'recv': 1},
    'libs/network/psnr/psnr.c': {'recv': 3},
    'libs/network/sceNpTrophy.c': {'fgets': 1},
    'libs/system/cellGame.c': {'fread': 1},
    'libs/system/cellSaveData.c': {'fgets': 3, 'fread': 3},
    'libs/system/sysPrxForUser.c': {'fread': 1},             # not on Windows
}
SKIP = re.compile(r'(^|/)(tests|third_party)/|win32_compat|stb_image\.h|stb_truetype\.h|_vulkan|_spirv|_msl|_metal|rsx_d3d12_|rsx_live_draw')


def strip(text):
    """Comments and strings blanked, lines kept."""
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', lambda m: re.sub(r'[^\n]', ' ', m.group(0)), text, flags=re.S)


def loose(text):
    """(line, call) of each call that is not between a begin and an end."""
    found, t = [], strip(text)
    for m in CALL.finditer(t):
        before = t[max(0, m.start() - 1500):m.start()]
        if before.rfind('vm_host_write_begin(') <= before.rfind('vm_host_write_end('): found.append((t.count('\n', 0, m.start()) + 1, m.group(1)))
    return found


def main():
    bad = seen = 0
    for base, tops in ((ROOT, ('game',)), (KIT, ('runtime', 'libs'))):
        for top in tops:
            for d, _, names in os.walk(os.path.join(base, top)):
                for n in names:
                    path = os.path.join(d, n); rel = os.path.relpath(path, base).replace('\\', '/')
                    if not n.endswith(('.c', '.cpp', '.h')) or SKIP.search(rel): continue
                    with open(path, encoding='utf-8', errors='replace') as f: got = loose(f.read())
                    seen += len(got); have, may = Counter(c for _, c in got), OWN.get(rel, {})
                    for call in sorted(set(have) | set(may)):
                        if have[call] == may.get(call, 0): continue
                        bad += 1
                        print(f'{rel}: {have[call]} x {call} without an announcement, {may.get(call, 0)} known; lines {[l for l, c in got if c == call]}')
    # the check itself: a call that lost its announcement is noticed
    good = 'vm_host_write_begin(p, n); /* fread( */ r = fread(p, 1, n, f); vm_host_write_end(p, n);'
    if loose(good) or loose(good.replace('vm_host_write_begin(p, n);', '')) != [(1, 'fread')] or loose(good + 'recv(s, p, n, 0);') != [(1, 'recv')]:
        bad += 1; print('the check itself is broken')
    print(f'{seen} calls that fill own memory, {bad} problems')
    if bad: print('Announce a call that fills game memory with vm_host_write_begin and _end; add one that fills own memory to OWN in', os.path.basename(__file__))
    return bad != 0


if __name__ == '__main__': sys.exit(main())
