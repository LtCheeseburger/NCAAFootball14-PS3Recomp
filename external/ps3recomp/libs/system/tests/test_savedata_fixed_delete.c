/* cellSaveDataFixedDelete: the picked save leaves the list, is kept in
 * savedata_deleted, and the done callback gets the PS3 structure.
 *
 * gcc -std=gnu17 -I include libs/system/tests/test_savedata_fixed_delete.c
 *   -ffunction-sections -Wl,--gc-sections -o test_savedata_fixed_delete
 * Run it in an empty folder: it leaves "dt" and "dt_deleted" there. */
#include "../cellSaveData.c"
#undef NDEBUG
#include <assert.h>
uint8_t* vm_base;
uint32_t ppu_vm_size;
int g_resv_store_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
void spu_coh_notify_write(uint32_t a) { (void)a; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
ps3_guest_caller_fn g_ps3_guest_caller;
void ps3_hle_register_ctx(uint32_t n, const char* s, void (*f)(ppu_context*)) { (void)n; (void)s; (void)f; }

enum { SETLIST = 0x100, SETBUF = 0x200, PREFIX = 0x300, NAME = 0x340, FIXED_CB = 0x800, DONE_CB = 0x900 };
static unsigned fixed_calls, done_calls, listed;
static s32 fixed_result, done_result, exc_result, size_kb;
static char done_name[32];

static void guest_callback(u32 opd, u64 cb, u64 get, u64 set, u64 a, u64 b, u64 c, u64 d, u64 e)
{
    (void)a; (void)b; (void)c; (void)d; (void)e;
    assert(vm_read32(cb) == 0 && vm_read32(cb + 16) == 0xCAFE);
    if (opd == FIXED_CB) {
        fixed_calls++; listed = vm_read32(get + 4);
        vm_write32(set, NAME);
        vm_write32(cb, (u32)fixed_result);
    } else {
        assert(opd == DONE_CB && !set); done_calls++;
        exc_result = (s32)vm_read32(get); size_kb = (s32)vm_read32(get + 36);
        memcpy(done_name, vm_base + get + 4, 32);
        for (u32 i = 44; i < 108; i++) assert(vm_base[get + i] == 0);
        vm_write32(cb, (u32)done_result);
    }
}
static void put(const char* path, size_t size)
{
    FILE* f = fopen(path, "wb"); assert(f);
    for (size_t i = 0; i < size; i++) fputc(i ? 'x' : 0, f);
    fclose(f);
}
static s32 del(const char* name)
{
    strcpy((char*)vm_base + NAME, name);
    fixed_calls = done_calls = 0; exc_result = 1;
    return cellSaveDataFixedDelete((void*)SETLIST, (void*)SETBUF, (void*)FIXED_CB, (void*)DONE_CB, ~0u, (void*)0xCAFE);
}
int main(void)
{
    strcpy(s_save_root, "dt");
    ensure_dirs("dt/TEST00001"); ensure_dirs("dt/TEST00002"); ensure_dirs("dt/OTHER");
    put("dt/TEST00001/PARAM.SFO", 8); put("dt/TEST00001/DATA", 1500);
    put("dt/TEST00002/PARAM.SFO", 8); put("dt/OTHER/PARAM.SFO", 8);
    vm_base = calloc(1, 0x200000); assert(vm_base);
    assert(cellSaveData_set_scratch_region(0x100000, 0x20000) == CELL_OK);
    strcpy((char*)vm_base + PREFIX, "TEST");
    vm_write32(SETLIST + 8, PREFIX); vm_write32(SETBUF, 16);
    g_ps3_guest_caller = guest_callback;

    fixed_result = 1;                                     /* the title stops: nothing is deleted */
    assert(del("TEST00001") == CELL_OK && fixed_calls == 1 && done_calls == 0 && listed == 2);
    assert(dir_has_save("dt/TEST00001"));
    fixed_result = -4;
    assert(del("TEST00001") == CELL_SAVEDATA_ERROR_CBRESULT && dir_has_save("dt/TEST00001"));
    fixed_result = 0;
    assert(del("../OTHER") == CELL_SAVEDATA_ERROR_PARAM && del("..") == CELL_SAVEDATA_ERROR_PARAM);
    assert(dir_has_save("dt/OTHER"));

    assert(del("TEST00001") == CELL_OK && done_calls == 1 && exc_result == CELL_OK && size_kb == 2);
    assert(!strcmp(done_name, "TEST00001") && !dir_exists("dt/TEST00001"));
    assert(dir_has_save("dt/TEST00002") && dir_has_save("dt/OTHER"));
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA("dt_deleted\\TEST00001.*", &fd);
    assert(h != INVALID_HANDLE_VALUE); FindClose(h);      /* the save can still be put back */

    assert(del("TEST00001") == CELL_OK && done_calls == 1 && exc_result == CELL_SAVEDATA_ERROR_NODATA && listed == 1);
    done_result = -2;
    assert(del("TEST00002") == CELL_SAVEDATA_ERROR_CBRESULT && !dir_exists("dt/TEST00002"));
    assert(ps3_savedata_busy() == 0);
    puts("Fixed delete checks passed");
}
