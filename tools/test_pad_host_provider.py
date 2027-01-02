"""cellPad host provider (patch 0023): a registered provider's report reaches
cellPadGetData, a port it leaves alone falls back, and rumble on a provider port
goes to the provider. And a controller on port 0 that goes away is reported gone
until it is back or a key is pressed. Compiles the real cellPad.c (XInput build) with gcc."""
import os, shutil, subprocess
from pathlib import Path
root = Path(__file__).resolve().parents[1]
out = root / 'build/pad-provider-test'
out.mkdir(parents=True, exist_ok=True)
source = r'''#include <windows.h>
static int key;                                  /* the one key held down, and the window in front is ours */
static SHORT fake_key(int k) { return k == key ? (SHORT)0x8000 : 0; }
static HWND fake_front(void) { return (HWND)1; }
static DWORD fake_owner(HWND h, DWORD* pid) { (void)h; *pid = GetCurrentProcessId(); return 1; }
#define GetAsyncKeyState fake_key
#define GetForegroundWindow fake_front
#define GetWindowThreadProcessId fake_owner
#include "cellPad.c"
#include <assert.h>
#include <stdlib.h>
uint8_t* vm_base;
uint32_t ppu_vm_size = 0x10000;
int g_resv_store_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
u32 cellGcm_flip_request_count(void) { return 0; }
void spu_coh_notify_write(uint32_t a) { (void)a; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}

static int rumble_port = -1; static u16 rumble_lo, rumble_hi;
static int first;                                /* there is one on port 0 too */
static int poll(int port, CellPadHostReport* r)
{
    if (port == 0 && first) { r->buttons = CELL_PAD_CTRL_CROSS; r->lx = r->ly = r->rx = r->ry = 128; return 1; }
    if (port != 1) return 0;                     /* port 1 always has an SDL pad */
    r->buttons = CELL_PAD_CTRL_CROSS | CELL_PAD_CTRL_UP;
    r->lx = 10; r->ly = 250; r->rx = 128; r->ry = 0; r->l2 = 7; r->r2 = 0;
    return 1;
}
static void rumble(int port, u16 lo, u16 hi) { rumble_port = port; rumble_lo = lo; rumble_hi = hi; }
static unsigned word(const uint8_t* b, int i) { return (unsigned)b[4 + 2*i] << 8 | b[5 + 2*i]; }
/* The status of port 0 as the title reads it, after a fresh look at the controllers. */
static unsigned port0(void)
{
    Sleep(PAD_POLL_INTERVAL_MS + 4);
    assert(cellPadGetInfo2((CellPadInfo2*)(uintptr_t)0x4000) == CELL_OK);
    const uint8_t* i = vm_base + 0x4000 + offsetof(CellPadInfo2, port_status);
    return (unsigned)i[0] << 24 | i[1] << 16 | i[2] << 8 | i[3];
}
static unsigned buttons0(void)
{
    Sleep(PAD_POLL_INTERVAL_MS + 4);
    assert(cellPadGetData(0, (CellPadData*)(uintptr_t)0x2000) == CELL_OK);
    return vm_base[0x2003] ? word(vm_base + 0x2000, 3) : 0xFFFF;   /* 0xFFFF: no report at all */
}
int main(int argc, char** argv)
{
    const int old_way = argc > 1;
    if (old_way) _putenv("PAD_LOST=0");
    vm_base = calloc(1, 0x10000);
    cellPad_set_host_provider(poll, rumble);
    assert(cellPadInit(7) == CELL_OK);
    Sleep(PAD_POLL_INTERVAL_MS + 4);
    assert(cellPadGetData(1, (CellPadData*)(uintptr_t)0x2000) == CELL_OK);
    const uint8_t* b = vm_base + 0x2000;
    assert(b[3] != 0);                           /* a report */
    assert(word(b, 2) & 0x10);                   /* UP (digital1) */
    assert(word(b, 3) == 0x40);                  /* CROSS (digital2) */
    assert(word(b, 4) == 128 && word(b, 5) == 0);   /* right stick x, y */
    assert(word(b, 6) == 10 && word(b, 7) == 250);  /* left stick x, y */
    static u8 act[2] = { 1, 200 };
    memcpy(vm_base + 0x3000, act, 2);
    assert(cellPadSetActDirect(1, (CellPadActParam*)(uintptr_t)0x3000) == CELL_OK);
    assert(rumble_port == 1 && rumble_lo == 200 * 257 && rumble_hi == 0xFFFF);
    rumble_port = -1;
    cellPadSetActDirect(2, (CellPadActParam*)(uintptr_t)0x3000);
    assert(rumble_port == -1);                   /* not a provider port */

    assert(port0() == CELL_PAD_STATUS_CONNECTED);        /* never a controller there: the keyboard's pad */
    key = 'Z'; assert(buttons0() == 0x40); key = 0;
    first = 1;
    assert(port0() & CELL_PAD_STATUS_CONNECTED);
    assert(buttons0() == 0x40);
    first = 0;                                           /* pulled out with the button down */
    if (old_way) { assert(port0() == CELL_PAD_STATUS_CONNECTED && buttons0() == 0); puts("old way PASS"); return 0; }
    assert(port0() == CELL_PAD_STATUS_ASSIGN_CHANGES);   /* gone, and said once */
    assert(port0() == 0 && buttons0() == 0xFFFF);
    first = 1;                                           /* back */
    assert(port0() == (CELL_PAD_STATUS_CONNECTED | CELL_PAD_STATUS_ASSIGN_CHANGES));
    assert(buttons0() == 0x40);
    first = 0;
    assert(port0() == CELL_PAD_STATUS_ASSIGN_CHANGES);
    key = 'Z';                                           /* or the player goes on with the keyboard */
    assert(port0() == (CELL_PAD_STATUS_CONNECTED | CELL_PAD_STATUS_ASSIGN_CHANGES) && buttons0() == 0x40);
    key = 0;
    assert(port0() == CELL_PAD_STATUS_CONNECTED && buttons0() == 0);
    puts("cellPad host provider PASS");
    return 0;
}
'''
fixture = out / 'test.c'
fixture.write_text(source)
cc = os.environ.get('CC') or (r'C:\msys64\ucrt64\bin\gcc.exe' if os.path.exists(r'C:\msys64\ucrt64\bin\gcc.exe') else shutil.which('gcc'))
inc = root / 'external/ps3recomp'
subprocess.run([cc, '-std=gnu17', '-UNDEBUG', '-I' + str(inc / 'include'), '-I' + str(inc / 'libs/input'),
                '-I' + str(inc / 'runtime/ppu'), '-I' + str(inc / 'runtime/memory'),
                str(fixture), '-o', str(out / 'test.exe'), '-luser32'], check=True)
subprocess.run([str(out / 'test.exe')], check=True)
subprocess.run([str(out / 'test.exe'), 'old'], check=True)
