"""cellPad host provider (patch 0023): a registered provider's report reaches
cellPadGetData, a port it leaves alone falls back, and rumble on a provider port
goes to the provider. Compiles the real cellPad.c (XInput build) with gcc."""
import os, shutil, subprocess
from pathlib import Path
root = Path(__file__).resolve().parents[1]
out = root / 'build/pad-provider-test'
out.mkdir(parents=True, exist_ok=True)
source = r'''#include "cellPad.c"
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
static int poll(int port, CellPadHostReport* r)
{
    if (port != 1) return 0;                     /* only port 1 has an SDL pad */
    r->buttons = CELL_PAD_CTRL_CROSS | CELL_PAD_CTRL_UP;
    r->lx = 10; r->ly = 250; r->rx = 128; r->ry = 0; r->l2 = 7; r->r2 = 0;
    return 1;
}
static void rumble(int port, u16 lo, u16 hi) { rumble_port = port; rumble_lo = lo; rumble_hi = hi; }
static unsigned word(const uint8_t* b, int i) { return (unsigned)b[4 + 2*i] << 8 | b[5 + 2*i]; }
int main(void)
{
    _putenv("PAD_NO_KEYBOARD=1");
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
